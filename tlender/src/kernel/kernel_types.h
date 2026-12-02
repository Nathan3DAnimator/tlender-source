// Shared kernel data: buffer layouts and the structs passed between kernel stages.
//
// All small scene data lives in one float buffer ("kfloats"), identical on CPU and GPU:
//   [ LUTs | KernelData | filter table | materials | lights | light CDF | objects ]
// The first three parts have fixed sizes; the offsets of the others are stored in KernelData.
// Integers are stored bit-cast (kint_as_float) so that large indices survive.
// Triangles live in their own per-side storage (fetch_triangle in kernel_globals.h).
#ifndef KERNEL_TYPES_H
#define KERNEL_TYPES_H

#include "kernel_compat.h"

// --- Lookup tables (sizes and offsets inside kfloats; computed by render_tables.c) --------
#define LUT_GGX_E 0                         // 32 x 32: rough, cos  (GGX, F = 1, single scattering)
#define LUT_GGX_EAVG (LUT_GGX_E + 1024)     // 32: rough
#define LUT_GLASS_E (LUT_GGX_EAVG + 32)     // 16^3: rough, cos, z  (eta > 1)
#define LUT_GLASS_EAVG (LUT_GLASS_E + 4096) // 16^2: rough, z
#define LUT_GLASS_INV_E (LUT_GLASS_EAVG + 256)
#define LUT_GLASS_INV_EAVG (LUT_GLASS_INV_E + 4096)
#define LUT_DIEL_S (LUT_GLASS_INV_EAVG + 256) // 16^3: rough, cos, z  (dielectric reflection layer)
#define LUT_DIEL_SAVG (LUT_DIEL_S + 4096)     // 32: z (hemispherical average Fresnel, as interpolation factor)
#define LUT_SHEEN_E (LUT_DIEL_SAVG + 32)      // 32 x 32: rough, cos
#define LUT_ON_E (LUT_SHEEN_E + 1024)         // 32 x 32: sigma, cos  (Fujii Oren-Nayar albedo)
#define LUT_ON_EAVG (LUT_ON_E + 1024)         // 32: sigma
#define LUT_BLACKBODY (LUT_ON_EAVG + 32)      // 7 x (3 + 3 + 4): Cycles' blackbody fit (R, G, B coefficients)
#define LUT_SIZE (LUT_BLACKBODY + 72)

// --- KernelData: scene constants --------------------------------------------------------
#define KD_OFFSET LUT_SIZE
#define KD_CAM_POS 0     // 3
#define KD_CAM_FWD 3     // 3
#define KD_CAM_RIGHT 6   // 3
#define KD_CAM_UP 9      // 3
#define KD_CAM_HALF_W 12 // tangent of half the horizontal field of view
#define KD_CAM_HALF_H 13
#define KD_CAM_APERTURE 14 // lens radius (m), 0 = pinhole
#define KD_CAM_FOCUS 15    // focus distance (m)
#define KD_CAM_BLADES 16   // int
#define KD_CAM_BLADE_ROT 17
#define KD_WIDTH 18  // int
#define KD_HEIGHT 19 // int
#define KD_WORLD 20  // 3: World color * strength
#define KD_WORLD_VOLUME 23 // int: material with the world volume, -1 = none
#define KD_MAX_BOUNCE 24   // int (6): total, diffuse, glossy, transmission, volume, transparent
#define KD_CLAMP_DIRECT 30
#define KD_CLAMP_INDIRECT 31
#define KD_FLAGS 32        // int: KD_FLAG_*
#define KD_NUM_MATERIALS 33
#define KD_NUM_LIGHTS 34
#define KD_NUM_OBJECTS 35
#define KD_MAT_OFFSET 36   // offsets into kfloats (ints)
#define KD_LIGHT_OFFSET 37
#define KD_CDF_OFFSET 38
#define KD_OBJ_OFFSET 39
#define KD_CAM_ORTHO 40        // int: camera type: 0 perspective, 1 orthographic (half sizes in meters), 2 panoramic
#define KD_NUM_LAMPS 41        // int: analytic lights (point, sun, spot, area) come first, then emissive triangles
#define KD_PIXEL_SPREAD 42     // angle covered by one pixel (bump mapping footprint)
#define KD_VOL_STEP 43         // ray marching step of heterogeneous volumes (m)
#define KD_VOL_MAX_STEPS 44    // int
#define KD_PIXEL_BASE 45       // pixel size at the camera (m): orthographic cameras
#define KD_NUM_IMAGES 46       // int
#define KD_IMAGE_OFFSET 47     // int: kfloats offset of the image records (KIMG_*)
// Render X (kernel_renderx.h); the Ray Tracing engine ignores these.
#define KD_ENGINE 48           // int: KENGINE_*
#define KD_X_FLAGS 49          // int: KD_X_*
#define KD_X_CACHE_RADIUS 50   // irradiance cache cell size, in pixels at the cell's distance
#define KD_X_CACHE_MASK 51     // int: cache entries - 1 (a power of two)
#define KD_X_THRESHOLD 52      // adaptive sampling noise threshold
#define KD_X_MIN_SAMPLES 53    // int: samples before a pixel can stop
#define KD_X_DIRECT_CUTOFF 54  // light samples weaker than this play Russian roulette with their shadow ray
#define KD_X_CACHE_STRIDE 55   // int: the cache prepass traces one path per stride x stride pixel block
#define KD_X_CACHE_PASSES 56   // int: prepass iterations (each one adds bounces)
#define KD_NUM_TRIS 57         // int: triangles; primitives from here on are spheres (particles: KD_FLAG_SPHERES)
#define KD_INFO_OFFSET 58      // int: kfloats offset of the primitive info records (hair strands, particles; KINFO_*)
#define KD_NUM_GRIDS 59        // int: sparse grid records of volume objects (kernel_grid.h)
#define KD_GRID_OFFSET 60      // int: kfloats offset of the grid records
#define KD_ATTR_OFFSET 61      // int: kfloats offset of the mesh attributes the materials read (render_attr.h)
// Motion blur (kernel_motion.h). 62..66 are the World's, 67..68 the lighting's.
#define KD_MB_STEPS 70          // int: positions over the shutter (2..MB_MAX_STEPS), 0 = no motion blur
#define KD_MB_FIRST 71          // int: first moving triangle
#define KD_MB_COUNT 72          // int: moving triangles (KD_MB_FIRST .. KD_MB_FIRST + KD_MB_COUNT - 1)
#define KD_MB_TRI_OFFSET 73     // int: kfloats offset of their records (KMT_*)
#define KD_MB_TRI_STRIDE 74     // int: floats per record
#define KD_MB_OBJ_OFFSET 75     // int: kfloats offset of the moving objects' transforms (KD_MB_STEPS x KMO_SIZE each)
#define KD_MB_CAM_OFFSET 76     // int: the camera at every step (KMC_SIZE each), -1 = a still camera
#define KD_MB_SHUTTER_OFFSET 77 // int: inverse CDF of the shutter curve (SHUTTER_TABLE_SIZE), -1 = flat
#define KD_MB_ROLLING 78        // rolling shutter duration (Cycles' 0..1), < 0 = none
#define KD_MB_FLAGS 79          // int: KD_MB_BLUR (rays get times; else only the Vector pass reads the motion), KD_MB_VECTOR
// The camera (kernel_camera.h, camera.h): KD_CAM_ORTHO is its type (0 perspective, 1 orthographic, 2 panoramic); a pixel
// at normalized coordinates (sx, sy) maps to (sx * HALF_W + OFF_X, sy * HALF_H + OFF_Y): the direction's tangents, the
// position on the image plane (m) or the panorama's own coordinates. The depth of field is KD_CAM_APERTURE (lens radius),
// KD_CAM_FOCUS, KD_CAM_BLADES and KD_CAM_BLADE_ROT.
#define KD_CAM_OFF_X 80        // shift (and the viewport's window through the camera)
#define KD_CAM_OFF_Y 81
#define KD_CAM_PANO 82         // int: CameraPano (camera.h) of a panoramic camera
#define KD_CAM_INV_RATIO 83    // 1 / aperture ratio (anamorphic bokeh: the lens sample's x is scaled by it)
#define KD_CAM_CLIP_NEAR 84    // clip start (m): camera rays start there
#define KD_CAM_CLIP_LEN 85     // clip end - clip start (m); 0 = no far clip
#define KD_CAM_FISH_FOV 86     // fisheye field of view (radians)
#define KD_CAM_FISH_LENS 87    // equisolid fisheye lens (mm)
#define KD_CAM_POLY_K 88       // 5: Fisheye Lens Polynomial k0..k4 (88..92)
#define KD_CAM_CYL_RADIUS 93   // Central Cylindrical: the cylinder's radius (the height is divided by it)
// Volumetric fog and light volumes (kernel_fog.h, render_fog.c; session R2 of the 0.08 wave: KD 96..103)
#define KD_FOG_OFFSET 96       // int: kfloats offset of the fog record (KFOG_*), -1 = no volumetric fog
#define KD_LVOL_OFFSET 97      // int: kfloats offset of the lamps' volumetric records (KLV_SIZE per lamp), -1 = none
// The sky and the rain (sky.h, rain.h): 104..111
#define KD_RAIN_DATA 104       // int: kfloats offset of the rain's block (kernel_rain_types.h), 0: no rain
#define KD_SCENE_TIME 105      // the scene's time (s: frame / fps): the rain's ripples and running water
// S35: things that move by a velocity (particle spheres: floats 4..6 of their record, m/s; volumes: their "velocity"
// grid, m/s in the object's space) are placed KD_MB_VEL_BASE + time * KD_MB_VEL_SPAN seconds from the frame (time: the
// path's, 0..1 of the shutter). Both 0: nothing moves (the renders without the option, every old scene).
#define KD_MB_VEL_BASE 106     // seconds from the frame to the shutter's opening (the Real-Time engine: to its sub-frame)
#define KD_MB_VEL_SPAN 107     // seconds the shutter is open (0: no path times)
#define KD_LTREE_OFFSET 108    // int: kfloats offset of the light tree (kernel_lighttree.h), 0: pick lights by power
#define KD_BLUE_NOISE 109      // int: blue noise across the screen (kernel_random.h): L, the samples per pixel block; 0: off
#define KD_SIZE 112

#define MB_MAX_STEPS 7          // the GPU's TLAS masks: bit 0 triangles, bit 1 spheres, bits 2..7 the time segments
#define KD_MB_BLUR 1            // the image is blurred: the rays sample the shutter and the moving triangles leave the static BVH
#define KD_MB_VECTOR 2          // the Vector pass (motion of the first hit in pixels per frame) is written
#define KD_MB_ROLL_COLUMNS 4    // the rolling shutter reads columns (R5: an upright phone), not rows
#define KD_MB_ROLL_REVERSE 8    // ... from the last one (the bottom row, the right column) to the first
#define SHUTTER_TABLE_SIZE 256
// Moving triangle records
#define KMT_OBJECT 0  // int: its motion object (KMO transforms)
#define KMT_DEFORM 1  // int: 1 = positions at every step, 0 = one set
#define KMT_NORMALS 2 // 9: corner normals in the object's space
#define KMT_POS 11    // 9 per position, in the object's space
// Motion object transforms (one per step): object -> world = T * R * S, interpolated as Cycles' decomposed transforms
#define KMO_POS 0     // 3: translation
#define KMO_ROT 3     // 4: rotation quaternion w x y z
#define KMO_SCALE 7   // 9: columns of the scale / shear matrix
// A rigid motion object (it only moves: every step's record repeats these) is traced as one box per time segment, the ray
// taken into its space at the ray's time (kernel_motion.h: mb_object_ray), as Cycles' object motion
#define KMO_FIRST 16  // int: its first moving triangle
#define KMO_COUNT 17  // int: its triangles; 0 = it deforms (each triangle has a box of its own)
#define KMO_SHIFT 18  // 3: where its triangles sit in the GPU's rigid level (pt.comp, binding 10)
#define KMO_BMIN 21   // 3: the bounds of its triangles in its space
#define KMO_BMAX 24   // 3
#define KMO_SIZE 27
// Camera at one step
#define KMC_POS 0     // 3
#define KMC_ROT 3     // 4: quaternion of the camera frame (columns right, up, -forward)
#define KMC_HALF 7    // 2: tangents of half the field of view
#define KMC_SIZE 9
// The World (kernel_world.h): its material record when it is not one color (else KD_WORLD), its importance map and
// the background light that samples it
#define KD_WORLD_MAT 62        // int: material record of the World's node program, -1 = the constant KD_WORLD
#define KD_WORLD_LIGHT 63      // int: light index of the background light, -1 = none
#define KD_WORLD_MAP 64        // int: kfloats offset of the map (WMAP_* layout), -1 = none
#define KD_WORLD_MAP_W 65      // int: map columns (u, around Z) and rows (v, from -Z to +Z)
#define KD_WORLD_MAP_H 66
// Lighting (kernel_light.h, render_light.c): light channels (light groups, or one per light for the light mixer).
// (62..66 are the World's, 70..79 motion blur's.)
#define KD_LG_COUNT 67         // int: channels the renderers accumulate besides the image (0: none)
#define KD_LG_WORLD 68         // int: the World's channel, -1: none
#define KD_AOV_VOLUME 69       // int: the channel of the volume AOV (S36: the media seen from the camera), -1: none

#define KENGINE_RT 0 // path tracer with Cycles' conventions
#define KENGINE_X 1  // Render X: the Redshift-inspired renderer

#define KD_X_CACHE 1    // secondary GI from the irradiance cache
#define KD_X_ADAPTIVE 2 // adaptive sampling

// Irradiance cache: RX_CACHE_ENTRIES entries of RX_CACHE_STRIDE uints (key, r, g, b, count): 5 MB, a quarter full
// at 4K with the default cell size.
#define RX_CACHE_STRIDE 5
#define RX_CACHE_ENTRIES (1 << 18)
#define RX_CACHE_BYTES (RX_CACHE_ENTRIES * RX_CACHE_STRIDE * 4) // one table (the renderers keep two)

// Bounce limits (Blender's Light Paths), indices after KD_MAX_BOUNCE.
#define BOUNCE_TOTAL 0
#define BOUNCE_DIFFUSE 1
#define BOUNCE_GLOSSY 2
#define BOUNCE_TRANSMISSION 3
#define BOUNCE_VOLUME 4
#define BOUNCE_TRANSPARENT 5

#define KD_FLAG_TRANSPARENT_SHADOWS 1 // some material lets shadow rays through (alpha, volume only)
#define KD_FLAG_VOLUMES 2             // some material or the World has a volume
#define KD_FLAG_SVM 4                 // some material runs a node program
#define KD_FLAG_LAMPS 8               // some light is a sun, spot or area light
#define KD_FLAG_SMOOTH 16             // some triangle has smooth (interpolated) normals
#define KD_FLAG_SPHERES 32            // some primitive is a sphere (particles rendered as Halo)
#define KD_FLAG_HAIR 64               // hair closures (Principled Hair, Hair, Hair Toon BSDF) or primitive info records (hair, Particle Info)
#define KD_FLAG_LIGHT_EXTRA 128       // some light has an IES profile, a gobo, a spread, no shadows or is a portal (KL_FLAGS)
#define KD_FLAG_LINKING 256           // light linking: some emitter lights only some objects (KL_LINK, KOBJ_LIGHT_SET)
#define KD_FLAG_SHADOW_LINKING 512    // shadow linking: some emitter is shadowed only by some objects (KL_SHADOW_LINK)
#define KD_FLAG_PORTALS 1024          // some area light is a portal of the World (KLF_PORTAL)
#define KD_FLAG_LIGHTGROUPS 2048      // the renderers accumulate light channels (KD_LG_COUNT)
#define KD_FLAG_SSS 4096              // some material makes a subsurface (random walk) lobe (KERNEL_FEATURE_SSS)
#define KD_FLAG_FOG (1 << 20)         // volumetric fog (kernel_fog.h, KD_FOG_OFFSET): a medium of the whole scene (light extra feature)
#define KD_FLAG_LVOL (1 << 21)        // some lamp has a volumetric record (scatter in the fog, its own light volume: KD_LVOL_OFFSET)
#define KD_FLAG_FILM_TRANSPARENT (1 << 22) // Film > Transparent: camera rays that leave the scene show no World (PathResult.alpha)
#define KD_FLAG_EMIT_SHADOWED (1 << 23) // some material's emission is darkened by the shadows (KMAT_FLAG_EMIT_SHADOWED)

// Kernel variants: the GPU shader is compiled with and without node programs and volumes (big code
// that costs registers and occupancy even when unused); the CPU has everything.
#ifndef KERNEL_FEATURE_SVM
#define KERNEL_FEATURE_SVM 1
#endif
#ifndef KERNEL_FEATURE_VOLUME
#define KERNEL_FEATURE_VOLUME 1
#endif
// Sun, spot and area lights: a specialization constant on the GPU (scenes with only point lights and
// emissive meshes leave their code out of the pipeline).
#ifndef KERNEL_FEATURE_LAMPS
#define KERNEL_FEATURE_LAMPS 1
#endif
// Render X (kernel_renderx.h): also a specialization constant, so the Ray Tracing engine doesn't pay for its code.
#ifndef KERNEL_FEATURE_RENDERX
#define KERNEL_FEATURE_RENDERX 1
#endif
// Smooth shading the Cycles way (KD_FLAG_SMOOTH: the BSDF side by the shading normal, the shadow terminator offset):
// also a specialization constant: scenes with only flat faces run the plain code (the GPU kernel was 5-10% slower with
// it, even where it changes nothing).
#ifndef KERNEL_FEATURE_SMOOTH
#define KERNEL_FEATURE_SMOOTH 1
#endif
// Spheres (particles, KD_FLAG_SPHERES): a specialization constant too, so the ray queries of scenes without them keep
// the plain loop. A sphere is a primitive after the triangles: its "triangle" record holds the center (p0) and the
// radius (p1.x), its attributes the material and the object.
#ifndef KERNEL_FEATURE_SPHERES
#define KERNEL_FEATURE_SPHERES 1
#endif
// Hair closures (KD_FLAG_HAIR: Principled Hair, Hair and Hair Toon BSDF, kernel_hair.h): a specialization constant, so
// scenes without them keep the plain closure loops (the fiber models are big, Huang's most of all).
// Lighting extras (render_light.c: IES, gobos, spread, portals, light / shadow linking, light channels): a
// specialization constant, so scenes without them keep the plain light code (bench-heavy was ~5% slower with it).
#ifndef KERNEL_FEATURE_LIGHT_EXTRA
#define KERNEL_FEATURE_LIGHT_EXTRA 1
#endif
#ifndef KERNEL_FEATURE_HAIR
#define KERNEL_FEATURE_HAIR 1
#endif
// Subsurface scattering by random walk (KD_FLAG_SSS, kernel_subsurface.h): a specialization constant, so scenes without
// it keep the plain path loop. Off, a subsurface lobe renders as the diffuse base (the realtime engine, Render X's cache).
#ifndef KERNEL_FEATURE_SSS
#define KERNEL_FEATURE_SSS 1
#endif

#define FILTER_TABLE_OFFSET (KD_OFFSET + KD_SIZE)
#define FILTER_TABLE_SIZE 256 // inverse CDF of the pixel filter, offsets in pixels
#define KFLOATS_FIXED (FILTER_TABLE_OFFSET + FILTER_TABLE_SIZE)

// --- Materials -------------------------------------------------------------------------
// Inputs of the Principled BSDF and Principled Volume nodes, with Blender's names. A node
// system produces these per shading point; without nodes they are the material's constants.
#define KMAT_BASE_COLOR 0 // 3
#define KMAT_METALLIC 3
#define KMAT_ROUGHNESS 4
#define KMAT_IOR 5
#define KMAT_ALPHA 6
#define KMAT_DIFFUSE_ROUGHNESS 7
#define KMAT_SSS_WEIGHT 8
#define KMAT_SSS_RADIUS 9 // 3
#define KMAT_SSS_SCALE 12
#define KMAT_SSS_IOR 13
#define KMAT_SSS_ANISOTROPY 14
#define KMAT_SPECULAR_IOR_LEVEL 15
#define KMAT_SPECULAR_TINT 16 // 3
#define KMAT_ANISOTROPIC 19
#define KMAT_ANISOTROPIC_ROTATION 20
#define KMAT_TRANSMISSION 21
#define KMAT_COAT_WEIGHT 22
#define KMAT_COAT_ROUGHNESS 23
#define KMAT_COAT_IOR 24
#define KMAT_COAT_TINT 25 // 3
#define KMAT_SHEEN_WEIGHT 28
#define KMAT_SHEEN_ROUGHNESS 29
#define KMAT_SHEEN_TINT 30 // 3
#define KMAT_EMISSION_COLOR 33 // 3
#define KMAT_EMISSION_STRENGTH 36
#define KMAT_THIN_FILM_THICKNESS 37
#define KMAT_THIN_FILM_IOR 38
#define KMAT_FLAGS 39 // int: KMAT_FLAG_*
#define KMAT_VOL_COLOR 40 // 3
#define KMAT_VOL_DENSITY 43
#define KMAT_VOL_ANISOTROPY 44
#define KMAT_VOL_ABSORPTION 45 // 3
#define KMAT_VOL_EMISSION_STRENGTH 48
#define KMAT_VOL_EMISSION_COLOR 49 // 3
#define KMAT_VOL_BLACKBODY 52
#define KMAT_VOL_BLACKBODY_TINT 53 // 3
#define KMAT_VOL_TEMPERATURE 56
#define KMAT_SVM_SURFACE 57 // int: kfloats offset of the surface node program, -1 = the constant Principled BSDF
#define KMAT_SVM_VOLUME 58  // int: offset of the volume node program, -1 = the constant Principled Volume
#define KMAT_EMISSION_ESTIMATE 59 // emitted radiance estimate (luminance), for picking emissive triangles
#define KMAT_SSS_METHOD 60 // int: SSS_* (the Principled BSDF's Subsurface Method)
#define KMAT_DISPERSION_SCALE 61 // Transmission Dispersion Scale
#define KMAT_DISPERSION_ABBE 62  // Transmission Dispersion Abbe Number
#define KMAT_SIZE 64

#define KMAT_FLAG_SURFACE 1      // has a surface shader (else the surface is invisible: volume only)
#define KMAT_FLAG_VOLUME 2       // has a Principled Volume inside
#define KMAT_FLAG_EMISSIVE 4     // emission can be non-zero (its triangles are lights)
#define KMAT_FLAG_SHADOW_PASS 8  // shadow rays may pass (alpha < 1 or no surface)
#define KMAT_FLAG_MULTISCATTER 16 // Multiscatter GGX (energy compensation), else plain GGX
#define KMAT_FLAG_VOLUME_HETERO 32 // the volume varies with position (ray marching instead of one step)
#define KMAT_FLAG_BLACK 64         // nothing connected to the output: an opaque black surface
#define KMAT_FLAG_HAIR 128         // the programs make hair closures or use the simulation textures (KD_FLAG_HAIR: the extended module)
#define KMAT_FLAG_SSS 256          // the surface can make a subsurface lobe (KD_FLAG_SSS)
#define KMAT_FLAG_EMIT_SHADOWED 512 // the emission is footage (a key plane, keyplane.h): no light of its own, and the
                                   // lights' shadows darken it (its visibility towards a picked light, KD_FLAG_EMIT_SHADOWED)

KSTRUCT(KPrincipled)
struct KPrincipled {
    vec3 base_color;
    float metallic, roughness, ior, alpha, diffuse_roughness;
    float subsurface_weight;
    vec3 subsurface_radius;
    float subsurface_scale, subsurface_ior, subsurface_anisotropy;
    int subsurface_method; // SSS_*
    float specular_ior_level;
    vec3 specular_tint;
    float anisotropic, anisotropic_rotation;
    float transmission_weight;
    float coat_weight, coat_roughness, coat_ior;
    vec3 coat_tint;
    float sheen_weight, sheen_roughness;
    vec3 sheen_tint;
    vec3 emission_color;
    float emission_strength;
    float thin_film_thickness, thin_film_ior; // nm (0.1 or less: no film) and the film's IOR (fresnel_thin_film)
    float dispersion_scale, dispersion_abbe;  // Transmission Dispersion (OpenPBR): the Abbe number over the scale, 0 none
};

KSTRUCT(KVolumeParams)
struct KVolumeParams {
    vec3 color;
    float density, anisotropy;
    vec3 absorption_color;
    float emission_strength;
    vec3 emission_color;
    float blackbody_intensity;
    vec3 blackbody_tint;
    float temperature;
};

KSTRUCT(KMaterial)
struct KMaterial {
    KPrincipled bsdf;
    KVolumeParams vol;
    int flags;
};

// --- Lights ------------------------------------------------------------------------------
// Cycles' conventions (measured against Blender 5.3):
//   point / spot: radiant intensity P / (4 pi) W/sr, a sphere of radiance I / (pi r^2) when r > 0;
//                 spot cone: smoothstep((cos - cos_half) / ((1 - cos_half) * blend));
//   sun: irradiance S (W/m^2) on a surface facing it, a disk of radiance S / (pi sin^2(angle / 2));
//   area: one-sided Lambertian emitter of radiance P / (pi A), A scaled by the object scale.
// None of them is visible to camera rays; reflections and refractions see them (with MIS).
#define KLIGHT_POINT 0
#define KLIGHT_SUN 1
#define KLIGHT_SPOT 2
#define KLIGHT_AREA 3
#define KLIGHT_TRIANGLE 4 // emissive mesh triangle
#define KLIGHT_BACKGROUND 8 // the World, sampled by its importance map (kernel_world.h)

#define KL_TYPE 0
#define KL_POS 1        // 3 (triangle lights: KL_POS = primitive index, int)
#define KL_DIR 4        // 3: direction the light points at (object -Z)
#define KL_STRENGTH 7   // 3: intensity (point, spot), radiance (sphere, area, sun disk) or irradiance (sun of angle 0)
#define KL_RADIUS 10    // sphere radius (point, spot)
#define KL_COS_HALF 11  // sun: cosine of half the angle; spot: cosine of half the cone
#define KL_SPOT_SMOOTH 12 // spot: 1 / ((1 - cos_half) * blend), 0 = hard edge
#define KL_AXIS_U 13    // 3: area light, full edge along the light's X
#define KL_AXIS_V 16    // 3: area light, full edge along Y
#define KL_AREA 19      // area of the light's surface (m^2)
#define KL_ELLIPSE 20   // int: 1 for disk / ellipse
#define KL_ONE_MINUS_COS 21 // sun: 1 - cos(half angle), computed without cancellation (0 = delta light)
// Lighting (render_light.c). Point, spot and sun lights keep their local X and Y axes (unit) in KL_AXIS_U / V: the
// frame of their IES profile and gobo.
#define KL_FLAGS 22     // int: KLF_*
#define KL_GROUP 23     // int: its light channel (KD_LG_COUNT), -1: none
#define KL_LINK 24      // int: bit mask of the receiver light sets it lights (-1: every object)
#define KL_SHADOW_LINK 25 // int: bit mask of the blocker light sets that cast its shadows (-1: every object)
#define KL_IES 26       // int: kfloats offset of its IES table (Cycles' layout: h count, v count, angles, values), -1
#define KL_GOBO 27      // int: image of its gobo, -1
#define KL_GOBO_SCALE 28 // spot / area: scale of the image over the cone / surface; sun: the image's size (m)
#define KL_GOBO_ROT 29  // radians around the light's axis
#define KL_SPREAD_TAN 30 // area: tan of half the spread (Cycles' tan_half_spread)
#define KL_SPREAD_NORM 31 // area: 1 / (tan(h) - h), the spread's normalization (Cycles' normalize_spread)
#define KL_SIZE 32

// The light tree (kernel_lighttree.h, render_lighttree.c). // Node record: box, emission cone, energy, links. A leaf is one light.
#define LTN_LO 0       // 3: bounds of the emitters (a distant node: unused)
#define LTN_HI 3       // 3
#define LTN_AXIS 6     // 3: the cone's axis (the emitters' mean direction of emission)
#define LTN_THETA_O 9  // half-angle of the cone that holds every emitter's axis (pi: any direction)
#define LTN_THETA_E 10 // how far from its axis an emitter emits (pi/2: a surface; pi: a sphere)
#define LTN_ENERGY 11  // power (W); a distant node: its importance, the same from everywhere
#define LTN_LEFT 12    // int: left child; a leaf: -(light + 1)
#define LTN_RIGHT 13   // int: right child
#define LTN_PARENT 14  // int: -1 at the root
#define LTN_FLAGS 15   // int: LTNF_*
#define LTN_SIZE 16
#define LTNF_DISTANT 1 // suns and the World: the same importance from every point
#define LTNF_BY_POWER 2 // the root between the distant and the local lights: split by power, as without the tree
// Block at KD_LTREE_OFFSET: [node count, 3 spare] [nodes] [the leaf node of each light (int)]
#define LT_HEADER 4


#define KLF_PORTAL 1    // area light: a portal of the World (samples the World through it, invisible to rays)
#define KLF_NO_SHADOW 2 // no shadow rays (Blender's use_shadow off)
#define KLF_SPREAD 4    // area light with a spread under 180 degrees
#define KLF_GOBO_SRGB 8 // the gobo image is sRGB-encoded (a picture; generated patterns are linear)

KSTRUCT(KLight)
struct KLight {
    int type;
    vec3 P, dir, strength;
    int prim;
    float radius, cos_half, spot_smooth, one_minus_cos;
    vec3 axis_u, axis_v;
    float area;
    bool ellipse;
    // Lighting (KD_FLAG_LIGHT_EXTRA ... KD_FLAG_LIGHTGROUPS; light_fetch leaves the defaults without them)
    int flags, group, link, shadow_link, ies, gobo;
    float gobo_scale, gobo_rot, spread_tan, spread_norm;
};

// --- Images ----------------------------------------------------------------------------
// Texels live in their own buffer (RGBA8 per uint, R in the low byte, bottom row first, alpha
// associated), read through ktex_fetch; kfloats holds one record per image. A UDIM image's record has its tile
// count and points at one record per tile (sorted by number), each one a plain image record with its number.
#define KIMG_OFFSET 0 // int: first texel; UDIM: kfloats offset of the first tile record
#define KIMG_WIDTH 1  // int
#define KIMG_HEIGHT 2 // int
#define KIMG_TILES 3  // int: UDIM tile count (0: a plain image); in a tile record, the tile number
#define KIMG_FORMAT 4 // int: KIMG_FORMAT_* of the texels
#define KIMG_SIZE 5
#define KIMG_FORMAT_RGBA8 0 // 8 bits per channel, R in the low byte
#define KIMG_FORMAT_RGBE 1  // float images (.hdr, .exr): Radiance's shared exponent (R, G, B mantissas, E), alpha 1
#define KIMG_FORMAT_RGBA16 2 // 16 bits per channel: two words per texel, R | G << 16 and B | A << 16

// --- Objects -------------------------------------------------------------------------
#define KOBJ_GENERATED 0 // 12: rows of the affine map world -> generated (texture space) coords
#define KOBJ_TFM 12      // 12: rows of the object -> world matrix (3 x 4)
#define KOBJ_ITFM 24     // 12: rows of the world -> object matrix
#define KOBJ_COLOR 36    // 3: object color (Object Info)
#define KOBJ_RANDOM 39   // random number per object (Object Info)
#define KOBJ_GRIDS 40    // int: its first grid record (volume objects, kernel_grid.h)
#define KOBJ_NGRIDS 41   // int: its grid records
#define KOBJ_LIGHT_SET 42  // int: its receiver light set (light linking, KL_LINK)
#define KOBJ_SHADOW_SET 43 // int: its blocker light set (shadow linking, KL_SHADOW_LINK)
#define KOBJ_SIZE 44

// --- Primitive info records (Hair Info, Particle Info) --------------------------------------
// A primitive can point at a record of its strand or particle (KTriangle.info, the kfloats offset is
// KD_INFO_OFFSET + info). Hair ribbons have UVs (side 0..1 across, intercept 0..1 from the root).
#define KPRIM_MESH 0     // KTriangle.kind
#define KPRIM_HAIR 1     // a hair strand's ribbon (hair_render.c)
#define KPRIM_PARTICLE 2 // a particle's sphere
#define KPRIM_BACKGROUND 3 // the World seen by a ray leaving the scene (shading_setup_background)
#define KPRIM_PART_MESH 4 // a triangle of a mesh instanced at a particle (a mesh otherwise: attributes, UVs)
#define KINFO_HAIR_RANDOM 0
#define KINFO_HAIR_LENGTH 1       // world length (m)
#define KINFO_HAIR_RADIUS_ROOT 2  // world radius at the root and at the tip (m)
#define KINFO_HAIR_RADIUS_TIP 3
#define KINFO_HAIR_ROOT_UV 4      // 2: the surface's UV at the root
#define KINFO_HAIR_SURFACE_COLOR 6 // 3: the surface material's color at the root
#define KINFO_HAIR_CURVE_NORMAL 9 // 3: the curve's normal (world; Blender's minimum twist start): elliptical fibers' major axis
#define KINFO_HAIR_SIZE 12
#define KINFO_PART_INDEX 0
#define KINFO_PART_RANDOM 1
#define KINFO_PART_AGE 2          // frames since its birth
#define KINFO_PART_LIFETIME 3     // frames
#define KINFO_PART_LOCATION 4     // 3
#define KINFO_PART_SIZE 7
#define KINFO_PART_VELOCITY 8     // 3 (m/s)
#define KINFO_PART_ANGULAR 11     // 3 (rad/s)
#define KINFO_PART_COLOR 14       // 3: the particle's color (Color over Life, else the object's color)
#define KINFO_PART_SIZE_REC 17

// --- Triangles and hits ------------------------------------------------------------------
KSTRUCT(KTriangle)
struct KTriangle {
    vec3 p0, p1, p2; // world space
    vec3 n0, n1, n2; // corner normals (the face normal for flat shading)
    float2 uv0, uv1, uv2;
    int mat, object, light; // light: index of this triangle's light, -1 if not emissive
    int info, kind;         // info record (-1 none) and KPRIM_*
};

KSTRUCT(Hit)
struct Hit {
    bool hit;
    float t;
    int prim;
    float u, v; // barycentrics of vertices 1 and 2
};

// The nearer crossing of a ray (unit d) with a sphere in (tmin, tmax), -1 when none. The closest approach is found
// first, then the roots from it (Haines et al., "Precision Improvements for Ray / Sphere Intersection"): small
// spheres far from the ray origin stay exact.
KFN float ksphere_intersect(vec3 o, vec3 d, vec3 c, float r, float tmin, float tmax) {
    vec3 oc = v3_sub(o, c);
    float b = v3_dot(oc, d);
    vec3 f = v3_sub(oc, v3_scale(d, b));
    float disc = r * r - v3_dot(f, f);
    if (disc < 0.0f) return -1.0f;
    float sq = sqrtf(disc);
    float q = b >= 0.0f ? -b - sq : -b + sq;
    float cc = v3_dot(oc, oc) - r * r;
    float t0 = q != 0.0f ? cc / q : 0.0f, t1 = q;
    if (t0 > t1) {
        float tmp = t0;
        t0 = t1;
        t1 = tmp;
    }
    if (t0 > tmin && t0 < tmax) return t0;
    if (t1 > tmin && t1 < tmax) return t1;
    return -1.0f;
}

// Everything known about a surface point, input to closure evaluation.
KSTRUCT(ShadingData)
struct ShadingData {
    vec3 P;
    vec3 Ng;       // geometric normal, facing the incoming ray
    vec3 N;        // shading normal, same side as Ng
    vec3 wo;       // direction towards the viewer (-ray direction)
    vec3 dPdu;     // tangent along the UV map's U (or a triangle edge without UVs)
    float2 uv;
    vec3 generated; // texture-space coordinates (bounding box mapped to 0..1)
    vec3 Po;        // P where the object is at the frame's time (P but on moving objects: kernel_motion.h); object coordinates
    bool backfacing; // the ray hit the back of the face (it is leaving a closed object)
    int mat, object, prim, light;
    int info, kind;  // the primitive's info record (-1 none) and KPRIM_*
    float ray_t;
    vec3 dudP, dvdP; // gradients of the UV map along the surface (UVs under a position offset)
    float footprint; // size of a pixel at this point (m), for bump mapping
    int path_flag;   // PATH_* bits of the ray that reached this point (Light Path node)
    int ray_depth, diffuse_depth, glossy_depth, transmission_depth, transparent_depth;
};

#define PATH_CAMERA 1
#define PATH_SHADOW 2
#define PATH_DIFFUSE 4
#define PATH_GLOSSY 8
#define PATH_SINGULAR 16
#define PATH_REFLECT 32
#define PATH_TRANSMIT 64
#define PATH_VOLUME 128
// The path's throughput has one channel left (red, green, blue): a dispersive glass then refracts only that channel's
// wavelength (closure_add_dispersive_glass). Set by the integrator before the surface is shaded.
#define PATH_MONO_R 256
#define PATH_MONO_G 512
#define PATH_MONO_B 1024
#define PATH_MONO (PATH_MONO_R | PATH_MONO_G | PATH_MONO_B)

// --- Closures --------------------------------------------------------------------------
#define LOBE_DIFFUSE 0     // Lambert / energy-preserving Oren-Nayar (roughness = sigma)
#define LOBE_SHEEN 1       // microfiber sheen (Charlie distribution)
#define LOBE_GGX 2         // microfacet reflection
#define LOBE_GLASS 3       // microfacet reflection + refraction
#define LOBE_SUBSURFACE 4  // random walk subsurface scattering (kernel_subsurface.h): weight without the albedo (f0), f90 the
                           // radius, eta the IOR, alpha_y the entry roughness, g the anisotropy, fresnel the SSS_* method
#define LOBE_TRANSLUCENT 5 // diffuse transmission
// Subsurface methods (the prop index of the Principled BSDF and the Subsurface Scattering node; 0 = Blender's default)
#ifndef SSS_RANDOM_WALK // also in kernel_svm_types.h (the node tables)
#define SSS_RANDOM_WALK 0      // Random Walk: radius x 1 / (4 pi) (Cycles 4+), refractive entry with the surface roughness and IOR
#define SSS_RANDOM_WALK_SKIN 1 // Random Walk (Skin): radius by albedo and IOR, half the entries diffuse, a rough refraction
#define SSS_BURLEY 2           // Christensen-Burley: walked like Random Walk with the same radius (no disk sampling)
#endif
// Hair lobes (kernel_hair.h, KERNEL_FEATURE_HAIR): evaluated and sampled in world space around the fiber, both sides of
// the ribbon. Fields reused per model (kernel_hair.h says which).
#define LOBE_HAIR_CHIANG 6   // Principled Hair BSDF, Chiang 2016 (far field, circular)
#define LOBE_HAIR_HUANG 7    // Principled Hair BSDF, Huang 2022 (microfacet, elliptical, near field)
#define LOBE_HAIR_REFLECT 8  // Hair BSDF, reflection (Kajiya-Kay style, from OSL)
#define LOBE_HAIR_TRANSMIT 9 // Hair BSDF, transmission
#define LOBE_HAIR_TOON 10    // Hair Toon BSDF (stylized: banded diffuse, shifted highlights)
// Toon BSDF (Cycles' bsdf_toon.h; the extended module, KERNEL_FEATURE_HAIR): alpha_x the size, alpha_y the smooth
#define LOBE_TOON_DIFFUSE 11 // constant inside a cone around the normal
#define LOBE_TOON_GLOSSY 12  // constant inside a cone around the mirror direction

#define FRESNEL_NONE 0
#define FRESNEL_F82 1          // conductor: Schlick with F82 tint (f0 = base color, f90b = b term)
#define FRESNEL_SCHLICK_IOR 2  // dielectric curve between f0 and f90 (Principled specular, coat)
#define FRESNEL_THIN_FILM 3    // a thin film over the dielectric: its Fresnel at the layer's normal (GGX: in f0; glass: in f90)
#define FRESNEL_CONDUCTOR 4    // physical conductor (Metallic BSDF): complex IOR, n in f0 and k in f90 (the extended module)
#define FRESNEL_REFRACTION 5   // glass lobe of the Refraction BSDF: no reflection, the tint passes whole but at total internal
                               // reflection (Cycles' refraction closure without Fresnel; the extended module)

#define LABEL_NONE 0
#define LABEL_REFLECT 1
#define LABEL_TRANSMIT 2
#define LABEL_DIFFUSE 4
#define LABEL_GLOSSY 8
#define LABEL_SINGULAR 16
#define LABEL_TRANSPARENT 32
#define LABEL_SUBSURFACE 64
#define LABEL_VOLUME 128

#define KMAX_LOBES 8

KSTRUCT(Lobe)
struct Lobe {
    int type;
    vec3 weight;
    float sample_weight;
    vec3 N, T;
    float alpha_x, alpha_y; // GGX roughness; diffuse/sheen roughness in alpha_x
    float eta;              // relative IOR (inside / outside, as seen from the incoming side)
    int fresnel;
    vec3 f0, f90;           // Fresnel colors (F82: f90 holds the b term); subsurface: albedo, radius
    vec3 tint_t;            // glass: transmission tint (reflection tint is in f0)
    float energy_scale;     // 1 / E: multiscatter GGX energy compensation
    float g;                // subsurface anisotropy
};

KSTRUCT(Closure)
struct Closure {
#ifndef KERNEL_GLSL
    Lobe lobes[KMAX_LOBES]; // GLSL: the private array g_lobes (no copies of the whole closure)
#endif
    bool lobes_enabled;       // false: only emission and transparency (shadow rays, light shaders)
    bool sss_diffuse;         // subsurface lobes evaluate as diffuse (Render X's cache prepass) instead of the random walk
    int n;
    vec3 emission;    // emitted radiance towards wo
    vec3 transparent; // weight of the straight pass-through (alpha, volume-only surfaces)
    float transparent_sample_weight;
    float sum_sample_weight;
    vec3 albedo;      // denoiser guide
};

KSTRUCT(BsdfEval)
struct BsdfEval {
    vec3 f;    // BSDF * |cos| (sum over lobes)
    float pdf; // combined pdf of closure_sample for this direction
};

KSTRUCT(BsdfSample)
struct BsdfSample {
    vec3 wi;
    vec3 weight; // f * |cos| / pdf, or the singular lobe's weight
    float pdf;   // 0 for singular (delta) samples
    int label;
    int lobe;
};

// --- Volumes -----------------------------------------------------------------------
KSTRUCT(VolumeCoeffs)
struct VolumeCoeffs {
    vec3 sigma_s, sigma_t, emission;
    float g;        // Henyey-Greenstein anisotropy (mean weighted by scattering when volumes overlap)
    float g_weight; // while accumulating: g holds sum(g * scattering) and this sum(scattering)
};

// Media the ray is travelling through: (material, object) of each volume it entered.
#define VSTACK_SIZE 4
KSTRUCT(VolumeStack)
struct VolumeStack {
    int mat[VSTACK_SIZE];
    int obj[VSTACK_SIZE];
    int n;
};

// --- Lights ------------------------------------------------------------------------
KSTRUCT(LightSample)
struct LightSample {
    bool valid;
    vec3 wi;
    float dist;
    vec3 L;    // radiance reaching P (or irradiance-like value for delta lights)
    float pdf; // solid angle pdf, without the selection probability; 0 for delta lights
    int prim;  // emissive triangle: its primitive (the radiance comes from its shader), else -1
    float u, v; // barycentrics of the sampled point on that triangle
    vec3 Pl;    // the point on the light the extras see (IES, gobo, spread)
};

KSTRUCT(LightHit)
struct LightHit {
    bool hit;
    float t;
    vec3 L;
    float pdf; // solid angle pdf light sampling would have had (without selection)
    vec3 Pl;   // the point on the light the extras see
};

#endif
