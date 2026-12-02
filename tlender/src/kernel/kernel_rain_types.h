// Layout of the rain's block in kfloats (KD_RAIN_DATA; rain.c writes it, kernel_rain.h reads it): a header, then the
// map's cells (RAIN_CELL_WORDS each, row by row: the real-time engine rewrites the rows a change touched in place).
#ifndef KERNEL_RAIN_TYPES_H
#define KERNEL_RAIN_TYPES_H

#define RAIN_MAP_W 0      // int: cells across the map
#define RAIN_MAP_H 1      // int: cells along
#define RAIN_X0 2         // the maps' corner and side (m, in the rain's sheared frame: x + shear_x z)
#define RAIN_Y0 3
#define RAIN_SIZE 4
#define RAIN_Z0 5         // the height map's range
#define RAIN_ZRANGE 6
#define RAIN_SHEAR 7      // 2
#define RAIN_WET 9        // how wet the surfaces the rain reaches get (0..1, once fully wet)
#define RAIN_PUDDLE 10    // how full the puddles get (0..1)
#define RAIN_DEPTH 11     // m: depth of a full puddle
#define RAIN_RIPPLES 12   // ripple strength (with the rain's intensity)
#define RAIN_STREAKS 13   // water running down the slopes
#define RAIN_INTENSITY 14 // mm/h
#define RAIN_DIR 15       // 3: the rain's direction of travel
#define RAIN_TOL 18       // m: how far below the rain's first surface a point still counts as reached
#define RAIN_FLAGS 19     // int: RAINF_*
#define RAIN_CELL 20      // m: the maps' cell
#define RAIN_TIME 21      // s since the rain started (-1: not yet)
#define RAIN_WET_TIME 22  // s until wet
#define RAIN_PUDDLE_TIME 23 // s until the puddles are full
#define RAIN_DRY_TIME 24  // s until a covered surface is dry
#define RAIN_SPLASHES 25  // splashes on the surfaces (with the intensity)
#define RAIN_DROPS 26     // drops running down the walls and windows the rain reaches (wet every material)
#define RAIN_DROP_SIZE 27 // m: their cells
#define RAIN_DROP_RUN 28  // how many of them run (with the intensity)
// wave 0.11
#define RAIN_CELLS_AT 29  // int: where the cells start (from the block's start): after the header and the objects' section
#define RAIN_OBJS 30      // int: the objects' table (from the block's start; 0: none): [count, RAIN_OBJ_REC per object]
#define RAIN_KIND 31      // int: RAIN_KIND_* (rain.h): 0 rain, 1 snow
#define RAIN_COVER 32     // 0..1: the snow cover on the surfaces it reaches, once full
#define RAIN_COVER_TIME 33 // s until full
#define RAIN_COVER_COS 34 // cos of the steepest slope that keeps snow
#define RAIN_COVER_Z 35   // m: the lowest height with snow
#define RAIN_SPLASH_SCALE 36 // the splashes' size
#define RAIN_DATA_SIZE 48 // the header; the objects' section and the cells follow

// A cell: [0] the first surface's height (16 bits) | the covered surface's (16 bits, 0: none) << 16, [1] puddle depth,
// flow, exposure, the wetness when the surface changed (8 bits each), [2] the rain second it changed (float, 0: since
// the rain started), [3] the moving objects' height there (16 bits, 0: none; wave 0.11).
#define RAIN_CELL_WORDS 4

#define RAINF_ON 1
#define RAINF_WET_ALL 2   // every surface gets wet (SVM_OP_RAIN_WET at the end of each surface program)
#define RAINF_SNOW_ALL 4  // every surface gets the snow cover (the same instruction)

// The moving objects (rain_obj.c, wave 0.11): each keeps its own wetness and snow per vertex and its running drops
// and their trails, in its reference shape (the mesh as it was when the rain started on it: the pattern stays on the
// deformed surface). A triangle finds its object and vertices through the "tl_rain" attribute (render_attr.h): per
// corner the reference position (xyz) and, as bits, (slot + 1) << 24 | vertex (0: not a moving object).
#define RAIN_OBJ_ATTR "tl_rain"
#define ROBJ_VERTS 0      // int: per vertex (from the block's start), one word: wet | snow << 8 | reached << 16 (8 bits each)
#define ROBJ_NV 1         // int: vertices
#define ROBJ_BLOBS 2      // int: the drops and trail pieces (RAIN_BLOB_WORDS each)
#define ROBJ_NBLOBS 3     // int
#define ROBJ_GRID 4       // int: the blobs by cell of the reference shape: [ROBJ_NBUCKETS + 1 starts][blob indices]
#define ROBJ_NBUCKETS 5   // int: a power of two (hashed cells)
#define ROBJ_CELL 6       // the grid's cell (reference units)
#define ROBJ_SCALE 7      // m per reference unit (the object's scale)
#define RAIN_OBJ_REC 8
// A blob: a capsule from A to B (reference units) of radius r: a drop (A = B, or B its tail while it runs) or a piece of
// the wet trail it left (h < 0: a thin film of height -h).
#define RAIN_BLOB_WORDS 8 // A xyz, r, B xyz, h
#define RAIN_OBJ_MAX 60   // slots (the attribute's 6 bits)

// The tolerance of the "reached by the rain" test: a sloped roof's point lies below its cell's highest point.
#define RAIN_TOLERANCE(cell) (0.05f + 1.5f * (cell))

#endif
