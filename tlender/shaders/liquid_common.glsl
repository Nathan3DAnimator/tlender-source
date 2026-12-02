// The liquid solver on the GPU (src/liquid_gpu.c records the passes; src/liquid_solver.c does the same on the CPU):
// the bindings, the push constants and the helpers every liquid shader shares.
#extension GL_EXT_control_flow_attributes : enable

// --- Grid (one index space of (nx+1)(ny+1)(nz+1) nodes: a cell and its three lower faces share the index) ---------
layout(std430, set = 0, binding = 0) buffer BU { vec4 g_u[]; };        // face velocities x, y, z
layout(std430, set = 0, binding = 1) buffer BUO { vec4 g_uo[]; };      // before the forces and the pressure (FLIP)
layout(std430, set = 0, binding = 2) buffer BACC { vec4 g_acc[]; };    // P2G sums: [0, N) momentum, [N, 2N) weights; u*
layout(std430, set = 0, binding = 3) buffer BCELL { uint g_cell[]; };  // bits 0-1 type, 4-6 valid A, 8-10 valid B
layout(std430, set = 0, binding = 4) buffer BPHI { float g_phi[]; };   // liquid SDF at the cell centers
layout(std430, set = 0, binding = 5) buffer BPCG { float g_pcg[]; };   // the CG's vectors (PCG_*) of N each
layout(std430, set = 0, binding = 6) buffer BTH { vec4 g_theta[]; };   // free surface fraction per face
layout(std430, set = 0, binding = 7) buffer BSRC { uint g_src[]; };    // bit 0 solid, bits 8-23 flow + 1
layout(std430, set = 0, binding = 8) buffer BSPHI { float g_sphi[]; }; // the solids' distance (m)
layout(std430, set = 0, binding = 9) buffer BSVEL { vec4 g_svel[]; };  // the solids' face velocities
layout(std430, set = 0, binding = 10) buffer BFVEL { vec4 g_fvel[]; }; // the inflows' velocity per cell
layout(std430, set = 0, binding = 11) buffer BCS { uint g_cstart[]; }; // by cell key: first particle (exclusive scan)
layout(std430, set = 0, binding = 12) buffer BCNT { uint g_count[]; }; // by cell key: counts, then cursors
// particles: source (A) and destination (B) of the sort's permutation; the descriptor set of the other parity swaps them
layout(std430, set = 0, binding = 13) buffer BAP { vec4 g_pos[]; };    // xyz, w: the id's bits
layout(std430, set = 0, binding = 14) buffer BAV { vec4 g_vel[]; };    // xyz, w: viscosity (< 0: dead)
layout(std430, set = 0, binding = 15) buffer BAC { vec4 g_c[]; };      // 3 per particle: C's rows; w: age, life, -
layout(std430, set = 0, binding = 16) buffer BBP { vec4 g_pos2[]; };
layout(std430, set = 0, binding = 17) buffer BBV { vec4 g_vel2[]; };
layout(std430, set = 0, binding = 18) buffer BBC { vec4 g_c2[]; };
layout(std430, set = 0, binding = 19) buffer BKEY { uint g_key[]; };   // [0, cap) keys, [cap, 2 cap) order
layout(std430, set = 0, binding = 20) buffer BSCR { uint g_scr[]; };   // counters, scalars, partial sums, scan sums
layout(std430, set = 0, binding = 21) buffer BMGF { float g_mgf[]; };  // coarse levels: x, b, r, d
layout(std430, set = 0, binding = 22) buffer BMGT { uint g_mgt[]; };   // coarse levels' types
layout(std430, set = 0, binding = 23) buffer BFLOW { vec4 g_flow[]; }; // per flow: behavior, viscosity, lifetime, -
layout(std430, set = 0, binding = 24) buffer BOUT { vec4 g_out[]; };   // display points / readback
layout(std430, set = 0, binding = 25) buffer BSPH { float g_sphi2[]; };// the surface grid's SDF (and a copy)
layout(std430, set = 0, binding = 26) buffer BSIX { uint g_six[]; };   // the surface grid's flags / vertex indices
layout(std430, set = 0, binding = 27) buffer BSVT { vec4 g_svert[]; }; // the surface's vertices
layout(std430, set = 0, binding = 28) buffer BSQD { uvec4 g_squad[]; };// the surface's quads

layout(push_constant) uniform PC {
    ivec4 dims;     // nx, ny, nz (cells), ncells
    ivec4 str;      // sx, sy, N (nodes), cap (particles)
    ivec4 real;     // rx, ry, rz, borders
    vec4 oh;        // origin xyz, h
    vec4 gdt;       // gravity xyz, dt
    vec4 par;       // flip ratio, base viscosity, compression, decompression
    ivec4 misc;     // pass arguments (color, level, array indices, counts)
    vec4 par2;      // sigma dt / rho, particles per cell, particle radius factor, step seed
} pc;

#define NX pc.dims.x
#define NY pc.dims.y
#define NZ pc.dims.z
#define NCELLS pc.dims.w
#define SX pc.str.x
#define SY pc.str.y
#define NN pc.str.z
#define CAP pc.str.w
#define HH pc.oh.w

#define LQC_AIR 0u
#define LQC_FLUID 1u
#define LQC_SOLID 2u

// SCR slots (uint): counters and scalars (floats as bits)
#define SCR_COUNT 0
#define SCR_NEXTID 1
#define SCR_TOTAL 2
#define SCR_CONV 4
#define SCR_ITER 5
#define SCR_MAXV 6
#define SCR_SCAL 8    // float scalars: 8 + PCGS_*
#define SCR_PART 64   // dot product partial sums (floats)
#define SCR_SUMS 65600 // scan block sums (3 levels)

#define PCGS_RZ 0
#define PCGS_DQ 1
#define PCGS_ALPHA 2
#define PCGS_BETA 3
#define PCGS_RR 4
#define PCGS_BNORM 5
#define PCGS_RZNEW 6
#define PCGS_TOL 7

#define PCG_P 0
#define PCG_RHS 1
#define PCG_R 2
#define PCG_Z 3
#define PCG_D 4
#define PCG_Q 5
#define PCG_DIAG 6
#define PCG_VISC 7

uint nidx(int i, int j, int k) { return uint(i) + uint(SX) * (uint(j) + uint(SY) * uint(k)); }
ivec3 nijk(uint id) { return ivec3(int(id % uint(SX)), int((id / uint(SX)) % uint(SY)), int(id / (uint(SX) * uint(SY)))); }
uint cell_key(int i, int j, int k) {
    int bx = NX >> 3, by = NY >> 3;
    uint b = uint((i >> 3) + bx * ((j >> 3) + by * (k >> 3)));
    return b * 512u + uint((i & 7) | ((j & 7) << 3) | ((k & 7) << 6));
}
ivec3 cell_of(vec3 p) {
    vec3 g = floor((p - pc.oh.xyz) / HH);
    return clamp(ivec3(g), ivec3(0), ivec3(NX - 1, NY - 1, NZ - 1));
}
uint ctype(uint id) { return g_cell[id] & 3u; }
float scalf(int s) { return uintBitsToFloat(g_scr[SCR_SCAL + s]); }
void set_scalf(int s, float v) { g_scr[SCR_SCAL + s] = floatBitsToUint(v); }
float pcg(int a, uint id) { return g_pcg[uint(a) * uint(NN) + id]; }
void set_pcg(int a, uint id, float v) { g_pcg[uint(a) * uint(NN) + id] = v; }

uint hash32(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
float rnd01(uint a, uint b, uint c) {
    uint h = hash32(a * 0x9E3779B1u ^ hash32(b + 0x85EBCA77u * c));
    return float(h >> 8) * (1.0 / 16777216.0);
}

// Dispatches larger than 65535 workgroups come as rows of 65535 (liquid_gpu.c's run)
uint gid() { return gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * (65535u * 256u); }
uint wgid() { return gl_WorkGroupID.x + gl_WorkGroupID.y * 65535u; }

// The active blocks (8^3 cells with liquid in them or in a neighbouring block): the fine grid's passes of the pressure
// and the velocity run only there (liquid_gpu.c's "active" pipelines: two workgroups of 256 per block)
#define SCR_NACT 7
#define SCR_BLOCKS (SCR_SUMS + 3 * 70000)  // flags (per block), then their scan, then the list
#define SCR_BLIST (SCR_BLOCKS + 2 * 65600)
uint act_node() {
    uint w = wgid();
    uint bi = w >> 1;
    if (bi >= g_scr[SCR_NACT]) return 0xFFFFFFFFu;
    uint b = g_scr[SCR_BLIST + bi];
    uint local = (w & 1u) * 256u + gl_LocalInvocationID.x;
    int bx = NX >> 3, by = NY >> 3;
    ivec3 c = ivec3(int(b % uint(bx)) * 8 + int(local & 7u), int((b / uint(bx)) % uint(by)) * 8 + int((local >> 3) & 7u),
                    int(b / uint(bx * by)) * 8 + int(local >> 6));
    return nidx(c.x, c.y, c.z);
}
// One workgroup per active block and colour: the 256 cells of the block with (x + y + z) & 1 == color (Gauss-Seidel)
uint act_node_color(int color) {
    uint bi = wgid();
    if (bi >= g_scr[SCR_NACT]) return 0xFFFFFFFFu;
    uint b = g_scr[SCR_BLIST + bi];
    uint li = gl_LocalInvocationID.x;
    int z = int(li >> 5), y = int((li >> 2) & 7u), x = 2 * int(li & 3u) + ((color + y + z) & 1);
    int bx = NX >> 3, by = NY >> 3;
    return nidx(int(b % uint(bx)) * 8 + x, int((b / uint(bx)) % uint(by)) * 8 + y, int(b / uint(bx * by)) * 8 + z);
}
