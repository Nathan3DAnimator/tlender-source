// Layout of the sky instruction's data (NODE_TEX_SKY; kernel_sky.h, sky.c).
#ifndef KERNEL_SKY_TYPES_H
#define KERNEL_SKY_TYPES_H

#define SKYF_DISC 1         // the sun's disc
#define SKYF_DISC_CAMERA 2  // ... only for camera rays (a sun lamp lights the scene)
#define SKYF_MOON 4
#define SKYF_STARS 8
#define SKYF_CLOUDS 16      // the clouds' transmittance image is valid
#define SKYF_WARP 32        // the baked clouds moved by the wind from SKYD_BAKE_TIME to KD_SCENE_TIME (the viewport)

#define SKYD_SUN_DIR 0      // 3
#define SKYD_SUN_HALF 3     // half the angular diameter
#define SKYD_SUN_ELEV 4
#define SKYD_SUN_BOTTOM 5   // 3: radiance at the disc's bottom and top elevations (Cycles' pixel_bottom / pixel_top)
#define SKYD_SUN_TOP 8      // 3
#define SKYD_MOON_DIR 11    // 3
#define SKYD_MOON_HALF 14
#define SKYD_MOON_RGB 15    // 3: radiance of the moon's lit face seen head on
#define SKYD_STARS 18       // brightness of the brightest stars (0: none)
#define SKYD_STAR_ROWS 19   // rows of the stars' grid from pole to pole
#define SKYD_STAR_SIZE 20   // angular radius of a star
#define SKYD_STAR_PROB 21   // probability of a star in a cell
#define SKYD_STAR_ROT 22    // 9: the sky's rotation (row-major)
#define SKYD_WIND 31        // 2: how fast the clouds' pattern moves (m/s, world X and Y)
#define SKYD_BAKE_TIME 33   // the scene time (s) the images were baked for
#define SKYD_CLOUD_H 34     // the height (m) the move is made at
#define SKYD_SIZE 35
#define SKY_WARP_SPEED 0.7f // of the wind speed: the coverage moves at 1, the shapes at 0.6, the detail at 0.9

#define NIN_TEX_SKY 1  // Vector
#define NOUT_TEX_SKY 1 // Color

// The lightning's block (wave 0.11, storm.h): after the SKYD_SIZE floats, p3 floats (0: none). Strikes whose flashes the
// kernel times by KD_SCENE_TIME (a frame's mean of their return strokes), each a header and its channel's segments in
// the gnomonic plane around its axis (straight 3D segments stay straight there).
#define LTB_COUNT 0         // strikes
#define LTB_DT 1            // s: the window a frame's light is the mean over (1 / fps)
#define LTB_HAZE 2          // m: the haze distance the channels fade into
#define LTB_HEADER 4
#define STK_T0 0            // s: the stepped leader starts
#define STK_LEADER 1        // s: until it reaches the ground (the first return stroke)
#define STK_TAU 2           // s: a return stroke's glow decay
#define STK_N 3             // return strokes (<= STORM_STROKES)
#define STK_OFF 4           // 6: each stroke's time after the leader
#define STK_AMP 10          // 6: and its brightness
#define STK_RGB 16          // 3: the channel's radiance at a stroke's peak
#define STK_GLOW 19         // the clouds' glow radiance at the peak (times the channel's color, normalized)
#define STK_CENTER 20       // 3: the lit part of the cloud (m from the origin)
#define STK_RADIUS 23       // m: its size
#define STK_KIND 24         // 0 cloud to ground, 1 inside the cloud (no channel)
#define STK_AXIS 25         // 3: the gnomonic plane's center direction
#define STK_WIDTH 28        // the channel's core half width (gnomonic units, ~radians)
#define STK_NSEG 29
#define STK_CC_AMP 30       // continuing current after the last stroke: brightness and decay (s)
#define STK_CC_TAU 31
#define STK_BBOX 32         // 4: the segments' bounds (x min, x max, y min, y max)
#define STK_DIST 36         // m: the channel's distance (aerial perspective)
#define STK_SIZE 40
#define SEG_SIZE 5          // x0, y0, x1, y1, branch level + 0.99 * the leader's arrival (0 top .. 1 ground)
#define STORM_STROKES 6
#define STORM_SEGS 48       // segments of a channel at most
#define STORM_KERNEL_STRIKES 12

#endif
