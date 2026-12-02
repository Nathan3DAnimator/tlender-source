// What DLSS does in each render engine (RenderSettings.dlss[engine], dlss.h): plain data, no Vulkan, so that scene.h can
// hold it. Render > DLSS in the Properties; the .tlend's "dlss" line (v70).
#pragma once

// The path tracers (Ray Tracing, Render X): the viewport's and the final render's denoiser.
// The Real-Time engine: DLSS_RT_* (its own denoiser and TSR, Ray Reconstruction in place of both, or Super
// Resolution in place of the TSR only).
// DLSS_DENOISER_DLSS falls back to Open Image Denoise in the viewport where DLSS cannot run (viewport_denoise.h).
enum { DLSS_DENOISER_OFF = 0, DLSS_DENOISER_DLSS = 1, DLSS_DENOISER_OIDN = 2 };
enum { DLSS_RT_OFF = 0, DLSS_RT_RR = 1, DLSS_RT_SR = 2 };

typedef struct DlssSettings {
    int viewport;      // DLSS_DENOISER_* (path tracers) or DLSS_RT_* (Real-Time)
    int final;         // F12 / Ctrl+F12: 0 Open Image Denoise (the Denoiser option), 1 DLSS; Real-Time: DLSS_RT_*
    int quality;       // viewport's DlssQuality (render scale)
    int final_quality; // the final render's DlssQuality (DLAA: denoise at the output resolution)
    int start_sample;  // the viewport denoises from this sample on, every pass while it renders (Cycles' Start Sample: 1)
} DlssSettings;

#define DLSS_ENGINES 3 // RenderEngine values

static inline void dlss_settings_default(DlssSettings* s) {
    s->viewport = 0;
    s->final = 0;
    s->quality = 2;       // Balanced
    s->final_quality = 0; // DLAA
    s->start_sample = 1;
}
