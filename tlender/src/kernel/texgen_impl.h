// The implementation numbers of texgen's kernels (texgen.c's table: procedurals, then generators, then the filters at
// TG_FILTER_BASE + TGF_*), shared by the C code and the Texture Graph's compute shaders (shaders/texgraph*.comp).
#ifndef TEXGEN_IMPL_H
#define TEXGEN_IMPL_H

#define TG_PERLIN 0
#define TG_FRACTAL 1
#define TG_CLOUDS 2
#define TG_CELLULAR 3
#define TG_VORONOI 4
#define TG_GAUSSIAN 5
#define TG_WHITE 6
#define TG_BNW 7
#define TG_ANISO 8
#define TG_TURB 9
#define TG_SCRATCHES 10
#define TG_STAINS 11
#define TG_CONCRETE 12
#define TG_RUST 13
#define TG_LEAKS 14
#define TG_DIRT 15
#define TG_SPOTS 16
#define TG_CRACKS 17
#define TG_LEAVES 18
#define TG_FINGERPRINTS 19
#define TG_CHIPPED 20
#define TG_GALVANIC 21
#define TG_BRICKS 22
#define TG_TILES 23
#define TG_CHECKER 24
#define TG_WAVES 25
#define TG_HEXAGON 26
#define TG_WEAVE 27
#define TG_LEATHER 28
#define TG_WOOD 29
#define TG_MARBLE 30
#define TG_STRIPES 31
#define TG_DOTS 32
#define TG_GRAD_LINEAR 33
#define TG_GRAD_RADIAL 34
#define TG_GRAD_ANGULAR 35
#define TG_GRAD_MIRROR 36
#define TG_EDGE_WEAR 37
#define TG_FIBER_WEAR 38
#define TG_DIRT_GEN 39
#define TG_DUST 40
#define TG_DRIP_RUST 41
#define TG_LEAKS_GEN 42
#define TG_POS_GRAD 43
#define TG_DIST3D 44
#define TG_CURV_GEN 45
#define TG_AO_GEN 46
#define TG_WN_GEN 47
#define TG_UV_BORDER 48
#define TG_MASK_BUILDER 49
#define TG_LIGHT 50
#define TG_THICK_GEN 51
#define TG_FILTER_BASE 52

#define TGF_BLUR 0
#define TGF_DIRBLUR 1
#define TGF_SHARPEN 2
#define TGF_HSL 3
#define TGF_LEVELS 4
#define TGF_CURVES 5
#define TGF_INVERT 6
#define TGF_CLAMP 7
#define TGF_WARP 8
#define TGF_SLOPE_BLUR 9
#define TGF_NORMAL_FROM_HEIGHT 10
#define TGF_HEIGHT_FROM_NORMAL 11
#define TGF_COMBINE_NORMALS 12
#define TGF_MASK_BLUR 13
#define TGF_POSTERIZE 14
#define TGF_MATFX_EDGE 15
#define TGF_MATFX_CAVITY 16
#define TGF_GRAYSCALE 17
#define TGF_THRESHOLD 18
#define TGF_COUNT 19

#define TG_CURVE_LUT 1024 // the Curves filter's table (tg_curves_table)

#endif
