// The MCP tool "render_image" (MCP, slice H3): the final render of the scene's camera, or of a chosen one, at a chosen
// frame and size, with the path tracer on the CPU. Main thread; no GPU.
//
// "render_image" {camera?, frame?, resolution?: [w, h], percent?, region?: [x, y, w, h], samples?, denoise?, max_size?,
// time_limit?, path?}. "region" is a window of the full image, in its pixels (y from the top), rendered 1:1: only the
// window's buffers are made, so a huge image can be looked at (or saved) in parts. Every argument is checked before
// anything renders. Nothing in the scene changes: a frame other than the current one is evaluated only while the
// render's own copy of the scene is made, inside the first call (as render_view).
//
// Memory: at most MCP_RENDER_MAX_PIXELS in one call (MCP_RENDER_MAX_PIXELS_DENOISE with the denoiser), and the pixel
// buffers' estimate stays under a quarter of the machine's RAM. Time: "time_limit" (1..1800 s) ends the samples early.
//
// The program's window waits only while the scene is copied and its tree built (the first call) and while the finished
// picture is turned into a PNG (the last one): the answer says how long each took. The samples run on threads (one
// core left free) and the denoiser on its own thread.
#pragma once
#include "mcp.h"

#define MCP_RENDER_MAX_PIXELS (3840 * 2160)         // about 0.6 GB of pixel buffers
#define MCP_RENDER_MAX_PIXELS_DENOISE (2048 * 2048) // about 0.8 GB, the denoiser's own memory included
#define MCP_RENDER_MAX_SIDE 16384                   // of the full image
#define MCP_RENDER_PICTURE_MAX 4096                 // longer side of the returned picture

int mcp_t_render_image(McpCall* c);
