// Kernel lookup tables (LUT_SIZE floats, layout in kernel/kernel_types.h). Computed on the first
// call (a fraction of a second); call it from the main thread before starting render threads.
#pragma once

const float* render_tables(void);
// The blackbody color (Rec.709, luminance 1) as the kernel computes it, without building the tables
void render_blackbody(float t, float out[3]);
// Builds the tables on a thread of their own (the startup: ~0.2 s while the GPU device is made); render_tables waits.
void render_tables_prefetch(void);
