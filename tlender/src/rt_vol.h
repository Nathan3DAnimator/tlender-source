// Real-time engine: volumetrics, depth of field and motion blur (rt_vol.c; session R2 of the 0.08 wave). Recorded into
// rt_view_frame's command buffer around the TSR:
//   before it, at the shading resolution: the volume objects' media and shadows, the fog's froxels (with the lamps' own
//   light volumes), the composite of both over the image (shaders/rt_vol.comp), then the depth of field (rt_dof.comp);
//   after it, at the output resolution: the motion blur (rt_mb.comp) into the displayed image, and after the post pass
//   the TSR's history put back (it stays sharp).
// A final render samples the lens and the shutter instead (rt_engine.c's accumulation): exact, like the path tracers.
#pragma once
#include "rt_gpu.h"

#define RTV_MAX 8 // volume objects the Real-Time engine ray marches (the nearest to the camera beyond that)

struct Scene;

void rt_vol_device_release(RtDev* r);
// The volumetrics' module with node programs is inside the driver's compiler (a join would wait for it).
bool rt_vol_device_busy(const RtDev* r);
void rt_vol_free(RtView* v);
// Before the TSR (B_COLOR holds the composited image): volumetrics and depth of field. p: this frame's set (histories).
void rt_vol_record_pre(VkCommandBuffer cmd, RtView* v, const RtFrameParams* fp, int p, int iw, int ih, int ow, int oh);
// After the TSR / upscaler: the motion blur into the displayed image (tsr[p]); true if it ran (rt_vol_record_post then).
bool rt_vol_record_mb(VkCommandBuffer cmd, RtView* v, const RtFrameParams* fp, int p, int iw, int ih, int ow, int oh);
// After the post pass: tsr[p] back to the TSR's own result.
void rt_vol_record_post(VkCommandBuffer cmd, RtView* v, int p);
// The volumetrics' module with node programs is compiling (volume materials show their constants meanwhile).
bool rt_vol_compiling(const RtView* v);
// The depth of field and the motion blur the frame's settings and camera ask for.
bool rt_vol_dof_active(const RtFrameParams* fp);
bool rt_vol_mb_active(const RtFrameParams* fp);
