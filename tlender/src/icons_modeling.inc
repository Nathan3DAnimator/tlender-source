// The modeling and topology icons, in two tones (MR-A of the modeling review; included by icons_raster.c).
// Style: the mesh / shape around in the base layer (thin lines, tinted by whoever draws: light on dark themes, dark on
// light ones), the element the tool acts on (vertex, edge, face, loop, the result of a boolean) after HI in the accent
// layer (drawn orange, the base cleared around it), and the action's arrow in the base layer. Grid 16 x 16, y down.
// Vertices: discs of r 1.6-2.4; edges: lines 1.8-2.4 wide; faces: fills kept 1.5 units inside the base outline.

// --- Selection modes ----------------------------------------------------------------------------------------------------
static const float I_VERTEX_SEL[] = { W(1.2f), R(3.5f, 2.5f, 13.5f, 12.5f, 0), HI, D(3.5f, 12.5f, 2.6f), END };
static const float I_EDGE_SEL[] = { W(1.2f), R(3.5f, 2.5f, 13.5f, 12.5f, 0), HI, W(2.4f), L(2.5f, 12.5f, 14.5f, 12.5f), END };
static const float I_FACE_SEL[] = { W(1.2f), R(2.5f, 2.5f, 13.5f, 13.5f, 0), HI, RF(5.0f, 5.0f, 11.0f, 11.0f, 0.4f), END };

// --- Extrude ------------------------------------------------------------------------------------------------------------
// Region: a block raised from the surface, its top face orange, an arrow up.
static const float I_TOOL_EXTRUDE[] = { W(1.3f), L(0.8f, 14.5f, 15.2f, 14.5f), L(4.0f, 14.5f, 4.0f, 9.0f), L(12.0f, 14.5f, 12.0f, 9.0f),
                                        L(8.0f, 6.0f, 8.0f, 3.4f), PF(3, 8.0f, 0.6f, 10.6f, 3.6f, 5.4f, 3.6f), HI,
                                        RF(3.0f, 6.6f, 13.0f, 9.4f, 0.5f), END };
// Along the normals: a curved surface (orange) and three arrows out of it, each along its normal.
static const float I_MT_EXTRUDE_NORMALS[] = { W(1.3f), L(8.0f, 10.0f, 8.0f, 7.0f), PF(3, 8.0f, 4.2f, 10.0f, 7.2f, 6.0f, 7.2f),
                                              L(4.19f, 10.85f, 2.92f, 8.13f), PF(3, 1.74f, 5.59f, 4.46f, 7.41f, 1.38f, 8.85f),
                                              L(11.81f, 10.85f, 13.08f, 8.13f), PF(3, 14.26f, 5.59f, 11.54f, 7.41f, 14.62f, 8.85f),
                                              HI, W(2.2f), AR(8.0f, 19.0f, 7.5f, 222, 318), END };
// Individual: two faces raised on their own, each with its arrow.
static const float I_MT_EXTRUDE_INDIV[] = { W(1.3f), L(0.8f, 14.5f, 15.2f, 14.5f), L(4.0f, 7.4f, 4.0f, 4.2f),
                                            PF(3, 4.0f, 1.2f, 6.2f, 4.4f, 1.8f, 4.4f), L(12.0f, 7.4f, 12.0f, 4.2f),
                                            PF(3, 12.0f, 1.2f, 14.2f, 4.4f, 9.8f, 4.4f), HI, RF(1.2f, 9.0f, 6.8f, 12.0f, 0.4f),
                                            RF(9.2f, 9.0f, 14.8f, 12.0f, 0.4f), END };
// To the cursor: a face (orange) and the mouse pointer it goes to.
static const float I_MT_EXTRUDE_CURSOR[] = { W(1.2f), A(0.6f), L(7.6f, 9.0f, 9.6f, 7.0f), A(1),
                                             PF(7, 9.0f, 0.5f, 9.0f, 7.1f, 10.65f, 5.56f, 11.8f, 7.8f, 12.85f, 7.3f, 11.7f, 5.12f,
                                                13.84f, 5.12f),
                                             HI, RF(1.5f, 9.5f, 7.5f, 14.5f, 0.5f), END };
// Vertices: a vertex pulled out into a new edge (the new vertex orange).
static const float I_MT_EXTRUDE_VERTS[] = { W(1.3f), L(3.5f, 12.5f, 10.5f, 5.5f), D(3.5f, 12.5f, 1.7f), W(1.0f), A(0.55f),
                                            L(1.0f, 15.0f, 3.5f, 12.5f), A(1), HI, D(12.3f, 3.7f, 2.4f), END };

// --- Inset, bevel, crease -----------------------------------------------------------------------------------------------
static const float I_HS_INSET[] = { W(1.3f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.6f), L(1.5f, 1.5f, 4.6f, 4.6f), L(14.5f, 1.5f, 11.4f, 4.6f),
                                    L(1.5f, 14.5f, 4.6f, 11.4f), L(14.5f, 14.5f, 11.4f, 11.4f), HI,
                                    RF(5.2f, 5.2f, 10.8f, 10.8f, 0.4f), END };
// Bevel: a sharp corner (faded) replaced by a chamfer (orange).
static const float I_HS_BEVEL[] = { W(1.3f), L(2.0f, 14.5f, 2.0f, 8.0f), L(8.0f, 2.0f, 14.5f, 2.0f), W(1.0f), A(0.4f),
                                    PL(3, 2.0f, 6.0f, 2.0f, 2.0f, 6.0f, 2.0f), A(1), HI, W(2.4f), L(2.0f, 8.6f, 8.6f, 2.0f), END };
// Vertex bevel: the edges of a vertex and the small new face that replaces it.
static const float I_MT_BEVEL_VERTS[] = { W(1.3f), L(8.0f, 0.8f, 8.0f, 4.0f), L(8.0f, 12.0f, 8.0f, 15.2f), L(0.8f, 8.0f, 4.0f, 8.0f),
                                          L(12.0f, 8.0f, 15.2f, 8.0f), HI, PF(4, 8.0f, 4.4f, 11.6f, 8.0f, 8.0f, 11.6f, 4.4f, 8.0f),
                                          END };
// Bevel weight: a rounded corner (orange) and a slider (the weight).
static const float I_MT_BEVEL_WEIGHT[] = { W(1.3f), L(2.0f, 15.0f, 2.0f, 9.0f), L(9.0f, 2.0f, 15.0f, 2.0f), W(1.2f), A(0.5f),
                                           L(6.5f, 12.8f, 15.0f, 12.8f), A(1), RF(10.4f, 10.6f, 12.4f, 15.0f, 0.5f), HI, W(2.2f),
                                           AR(9.0f, 9.0f, 7.0f, 180, 270), END };
// Crease: the smooth surface (faded) pulled into a sharp ridge; the creased edge orange.
static const float I_HS_CREASE[] = { W(1.1f), A(0.45f), AR(8.0f, 16.5f, 7.0f, 205, 335), A(1), W(1.3f),
                                     PL(3, 1.0f, 14.0f, 8.0f, 3.5f, 15.0f, 14.0f), HI, W(2.3f), PL(3, 5.4f, 7.4f, 8.0f, 3.5f, 10.6f, 7.4f),
                                     END };

// --- Loops and cuts -----------------------------------------------------------------------------------------------------
// Loop cut: a strip of quads and the new loop across it (orange, through the borders).
static const float I_HS_LOOPCUT[] = { W(1.2f), R(1.5f, 3.5f, 14.5f, 12.5f, 0.6f), L(5.8f, 3.5f, 5.8f, 12.5f), L(10.2f, 3.5f, 10.2f, 12.5f),
                                      HI, W(2.0f), L(0.4f, 8.0f, 15.6f, 8.0f), END };
// Offset edge loop: the selected loop and a new one on each side (orange).
static const float I_MT_OFFSET_LOOP[] = { W(1.2f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.6f), W(1.7f), L(1.5f, 8.0f, 14.5f, 8.0f), HI, W(1.8f),
                                          L(1.5f, 4.3f, 14.5f, 4.3f), L(1.5f, 11.7f, 14.5f, 11.7f), END };
// Subdivide edge ring: the ring's edges (orange) joined at their middles.
static const float I_MT_RING_CONNECT[] = { W(1.2f), L(1.5f, 3.0f, 14.5f, 3.0f), L(1.5f, 13.0f, 14.5f, 13.0f), A(0.75f), W(1.1f),
                                           L(1.5f, 8.0f, 14.5f, 8.0f), A(1), HI, W(2.0f), L(1.5f, 3.0f, 1.5f, 13.0f),
                                           L(5.8f, 3.0f, 5.8f, 13.0f), L(10.2f, 3.0f, 10.2f, 13.0f), L(14.5f, 3.0f, 14.5f, 13.0f), END };
// Connect vertex path: two vertices (orange) and the new edge between them through the face.
static const float I_MT_VERT_CONNECT[] = { W(1.2f), R(2.0f, 2.0f, 14.0f, 14.0f, 0.4f), W(1.3f), L(2.0f, 14.0f, 14.0f, 2.0f), HI,
                                           D(2.0f, 14.0f, 2.4f), D(14.0f, 2.0f, 2.4f), END };
// Knife: a face, the blade and the cut drawn across the face (orange).
static const float I_HS_KNIFE[] = { W(1.2f), R(1.0f, 6.0f, 10.0f, 15.0f, 0.5f), PF(4, 8.8f, 7.2f, 13.6f, 2.2f, 15.2f, 3.8f, 10.4f, 8.8f),
                                    W(2.0f), L(14.6f, 3.0f, 15.6f, 2.0f), HI, W(1.9f), PL(3, 0.4f, 12.6f, 4.4f, 10.0f, 7.8f, 10.8f),
                                    END };
// Bisect: an object and the cutting plane (orange line).
static const float I_HS_BISECT[] = { W(1.2f), C(8.0f, 8.0f, 5.5f), A(0.5f), W(1.0f), L(9.6f, 9.3f, 10.6f, 11.0f), A(1), HI, W(2.0f),
                                     L(0.6f, 13.2f, 15.4f, 2.8f), END };

// --- Building faces -----------------------------------------------------------------------------------------------------
// Poly Build: a quad, a new vertex (orange) and the face it will make (faded).
static const float I_MT_POLYBUILD[] = { W(1.2f), PG(4, 1.5f, 14.5f, 1.5f, 6.0f, 8.0f, 6.0f, 8.0f, 14.5f), A(0.55f),
                                        PL(3, 8.0f, 6.0f, 13.5f, 2.5f, 8.0f, 14.5f), A(1), HI, D(13.5f, 2.5f, 2.2f), END };
// Spin: the profile (orange) turned around the center, the arc arrow.
static const float I_HS_SPIN[] = { W(1.4f), AR(8.0f, 8.0f, 5.6f, 200, 420), PF(3, 9.1f, 13.9f, 11.65f, 14.3f, 9.95f, 11.4f), D(8.0f, 8.0f, 1.2f),
                                   HI, W(2.3f), L(4.4f, 7.4f, 0.6f, 6.7f), END };
// Bridge: two loops and the faces between them (orange edges).
static const float I_HS_BRIDGE[] = { W(1.3f), E(3.2f, 8.0f, 2.0f, 5.8f), E(12.8f, 8.0f, 2.0f, 5.8f), HI, W(1.7f), L(5.6f, 4.3f, 10.4f, 4.3f),
                                     L(5.8f, 8.0f, 10.2f, 8.0f), L(5.6f, 11.7f, 10.4f, 11.7f), END };
// Grid fill: a hole's border and the grid that closes it (orange).
static const float I_HS_GRIDFILL[] = { W(1.4f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.6f), HI, W(1.3f), L(5.8f, 3.6f, 5.8f, 12.4f),
                                       L(10.2f, 3.6f, 10.2f, 12.4f), L(3.6f, 5.8f, 12.4f, 5.8f), L(3.6f, 10.2f, 12.4f, 10.2f), END };
// Fill: an n-gon's border and its new face.
static const float I_MT_FILL[] = { W(1.3f), PG(5, 8.0f, 1.2f, 14.8f, 6.1f, 12.2f, 14.6f, 3.8f, 14.6f, 1.2f, 6.1f), HI,
                                   PF(5, 8.0f, 4.6f, 11.6f, 7.3f, 10.2f, 11.9f, 5.8f, 11.9f, 4.4f, 7.3f), END };
// Poke: a vertex in the middle of the face, joined to its corners.
static const float I_HS_POKE[] = { W(1.2f), R(1.5f, 1.5f, 14.5f, 14.5f, 0), L(1.5f, 1.5f, 14.5f, 14.5f), L(14.5f, 1.5f, 1.5f, 14.5f), HI,
                                   D(8.0f, 8.0f, 2.4f), END };
// Triangulate: a quad split by a new diagonal (orange).
static const float I_MT_TRIANGULATE[] = { W(1.3f), R(2.0f, 2.0f, 14.0f, 14.0f, 0.3f), HI, W(2.0f), L(3.0f, 13.0f, 13.0f, 3.0f), END };
// Triangles to quads: the old diagonal (faded) gone, the quad's border orange.
static const float I_MT_TRIS_TO_QUADS[] = { W(1.2f), A(0.75f), L(5.4f, 10.6f, 6.8f, 9.2f), L(8.0f, 8.0f, 9.0f, 7.0f),
                                            L(10.2f, 5.8f, 10.6f, 5.4f), A(1), HI, W(1.8f), R(2.0f, 2.0f, 14.0f, 14.0f, 0.3f), END };
// Subdivide: a quad cut into four (the new edges orange).
static const float I_HS_SUBDIV[] = { W(1.3f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.6f), HI, W(1.7f), L(8.0f, 3.4f, 8.0f, 12.6f),
                                     L(3.4f, 8.0f, 12.6f, 8.0f), END };
// Split: the selected faces (orange) loose from the rest, side by side.
static const float I_MT_SPLIT[] = { W(1.3f), R(1.0f, 4.0f, 7.4f, 12.0f, 0.3f), W(1.0f), A(0.5f), L(7.4f, 2.0f, 7.4f, 14.0f), A(1), HI,
                                    RF(9.0f, 4.0f, 15.0f, 12.0f, 0.4f), END };

// --- Dissolve -----------------------------------------------------------------------------------------------------------
static const float I_MT_DISSOLVE_VERTS[] = { W(1.3f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.4f), W(1.0f), A(0.4f), L(8.0f, 1.5f, 8.0f, 14.5f),
                                             L(1.5f, 8.0f, 14.5f, 8.0f), A(1), HI, W(1.6f), C(8.0f, 8.0f, 2.5f), END };
static const float I_MT_DISSOLVE_EDGES[] = { W(1.3f), R(1.5f, 2.5f, 14.5f, 13.5f, 0.4f), HI, W(2.0f), L(8.0f, 4.4f, 8.0f, 6.0f),
                                             L(8.0f, 7.4f, 8.0f, 8.8f), L(8.0f, 10.2f, 8.0f, 11.6f), END };
static const float I_MT_DISSOLVE_FACES[] = { W(1.3f), R(1.0f, 3.5f, 15.0f, 12.5f, 0.4f), W(1.0f), A(0.45f), L(5.7f, 3.5f, 5.7f, 12.5f),
                                             L(10.3f, 3.5f, 10.3f, 12.5f), A(1), HI, A(0.8f), RF(2.8f, 5.3f, 13.2f, 10.7f, 0.4f), END };
// Limited dissolve: two faces almost in one plane (the edge between them faded) and the angle limit (orange arc).
static const float I_HS_DISSOLVE[] = { W(1.3f), PG(5, 1.0f, 15.0f, 1.0f, 9.5f, 8.0f, 7.5f, 15.0f, 9.5f, 15.0f, 15.0f), W(1.0f), A(0.4f),
                                       L(8.0f, 7.5f, 8.0f, 15.0f), A(1), HI, W(1.7f), AR(8.0f, 7.5f, 4.6f, 197, 343), W(1.4f),
                                       L(8.0f, 0.6f, 8.0f, 2.2f), END };

// --- LoopTools and edge flow --------------------------------------------------------------------------------------------
static const float I_HS_CIRCLE[] = { W(1.0f), A(0.5f), C(8.0f, 8.0f, 5.8f), A(1), HI, D(8.0f, 2.2f, 1.5f), D(13.0f, 5.1f, 1.5f),
                                     D(13.0f, 10.9f, 1.5f), D(8.0f, 13.8f, 1.5f), D(3.0f, 10.9f, 1.5f), D(3.0f, 5.1f, 1.5f), END };
// Relax: an uneven loop (its vertices in and out) eased into an even, smooth one (orange).
static const float I_MT_LT_RELAX[] = { W(1.2f), A(0.75f), PG(8, 15.2f, 8.0f, 11.96f, 11.96f, 8.0f, 15.2f, 4.04f, 11.96f, 0.8f, 8.0f, 4.04f,
                                                         4.04f, 8.0f, 0.8f, 11.96f, 4.04f),
                                       A(1), HI, W(1.9f), C(8.0f, 8.0f, 3.5f), END };
// Space: vertices at equal steps (orange) under a ruler.
static const float I_MT_LT_SPACE[] = { W(1.2f), L(1.5f, 3.6f, 14.5f, 3.6f), L(1.5f, 1.8f, 1.5f, 5.4f), L(5.83f, 2.4f, 5.83f, 4.8f),
                                       L(10.17f, 2.4f, 10.17f, 4.8f), L(14.5f, 1.8f, 14.5f, 5.4f), W(1.0f), A(0.5f),
                                       L(1.5f, 11.0f, 14.5f, 11.0f), A(1), HI, D(1.9f, 11.0f, 1.7f), D(5.83f, 11.0f, 1.7f),
                                       D(10.17f, 11.0f, 1.7f), D(14.1f, 11.0f, 1.7f), END };
// Flatten: a wavy row (faded) pressed into a plane (orange) from both sides.
static const float I_MT_LT_FLATTEN[] = { W(1.0f), A(0.45f), PL(5, 1.0f, 9.5f, 4.5f, 6.0f, 8.0f, 10.5f, 11.5f, 6.0f, 15.0f, 9.0f), A(1),
                                         W(1.3f), L(8.0f, 0.6f, 8.0f, 3.0f), PF(3, 8.0f, 5.4f, 10.0f, 2.8f, 6.0f, 2.8f),
                                         L(8.0f, 15.4f, 8.0f, 13.0f), PF(3, 8.0f, 10.6f, 10.0f, 13.2f, 6.0f, 13.2f), HI, W(2.2f),
                                         L(0.8f, 8.0f, 15.2f, 8.0f), END };
// Edge flow: the middle loop (orange) curved like the loops beside it.
static const float I_MT_EDGE_FLOW[] = { W(1.2f), AR(14.0f, 8.0f, 11.0f, 147, 213), AR(24.0f, 8.0f, 11.0f, 147, 213), A(0.5f), W(1.0f),
                                        L(3.0f, 3.0f, 13.0f, 3.0f), L(3.0f, 13.0f, 13.0f, 13.0f), A(1), HI, W(2.0f),
                                        AR(19.0f, 8.0f, 11.0f, 147, 213), END };
// Smooth: a jagged row (faded) and the smooth curve it becomes (orange).
static const float I_MT_SMOOTH[] = { W(1.2f), A(0.6f), PL(7, 0.8f, 4.6f, 3.2f, 1.0f, 5.6f, 5.2f, 8.0f, 1.0f, 10.4f, 5.2f, 12.8f, 1.0f,
                                                         15.2f, 4.6f),
                                     A(1), L(8.0f, 6.4f, 8.0f, 8.0f), PF(3, 8.0f, 10.2f, 10.0f, 7.6f, 6.0f, 7.6f), HI, W(2.0f),
                                     AR(4.75f, 14.0f, 3.25f, 180, 360), AR(11.25f, 12.0f, 3.25f, 0, 180), END };
// Randomize: the vertices of a row (faded) scattered (orange).
static const float I_MT_RANDOMIZE[] = { W(1.0f), A(0.45f), L(1.0f, 8.0f, 15.0f, 8.0f), A(1), HI, D(3.0f, 4.0f, 1.5f), D(9.5f, 2.6f, 1.5f),
                                        D(13.5f, 6.0f, 1.5f), D(6.0f, 11.0f, 1.5f), D(11.5f, 13.0f, 1.5f), D(2.4f, 13.6f, 1.3f), END };

// --- Moving vertices ----------------------------------------------------------------------------------------------------
// Edge slide: the edge (orange) between its two rails, arrows both ways.
static const float I_HS_SLIDE[] = { W(1.2f), L(1.5f, 2.0f, 1.5f, 14.0f), L(14.5f, 2.0f, 14.5f, 14.0f), L(10.2f, 8.0f, 11.6f, 8.0f),
                                    PF(3, 13.4f, 8.0f, 11.2f, 6.2f, 11.2f, 9.8f), L(5.8f, 8.0f, 4.4f, 8.0f),
                                    PF(3, 2.6f, 8.0f, 4.8f, 6.2f, 4.8f, 9.8f), HI, W(2.2f), L(8.0f, 2.0f, 8.0f, 14.0f), END };
// Vertex slide: a vertex (orange) on its edge, arrows along it.
static const float I_MT_VERT_SLIDE[] = { W(1.3f), L(1.5f, 13.0f, 14.5f, 3.0f), PF(3, 15.0f, 2.6f, 13.55f, 5.37f, 11.97f, 3.31f),
                                         PF(3, 1.0f, 13.4f, 2.45f, 10.63f, 4.03f, 12.69f), HI, D(8.0f, 8.0f, 2.4f), END };
// Shrink / fatten: a surface (orange) between its offsets in and out (faded).
static const float I_HS_SHRINK[] = { W(1.1f), A(0.5f), AR(8.0f, 14.5f, 9.5f, 222, 318), AR(8.0f, 14.5f, 2.4f, 200, 340), A(1), W(1.2f),
                                     L(8.0f, 3.2f, 8.0f, 1.2f), PF(3, 8.0f, 0.0f, 9.4f, 1.8f, 6.6f, 1.8f), HI, W(2.2f),
                                     AR(8.0f, 14.5f, 5.8f, 212, 328), END };
// Push / pull: vertices (orange) moved to or from the center.
static const float I_MT_PUSH_PULL[] = { W(1.3f), D(8.0f, 8.0f, 1.3f), L(10.0f, 8.0f, 11.6f, 8.0f), PF(3, 14.8f, 8.0f, 11.6f, 6.2f, 11.6f, 9.8f),
                                        L(6.0f, 8.0f, 4.4f, 8.0f), PF(3, 1.2f, 8.0f, 4.4f, 6.2f, 4.4f, 9.8f), L(8.0f, 10.0f, 8.0f, 11.6f),
                                        PF(3, 8.0f, 14.8f, 6.2f, 11.6f, 9.8f, 11.6f), L(8.0f, 6.0f, 8.0f, 4.4f),
                                        PF(3, 8.0f, 1.2f, 6.2f, 4.4f, 9.8f, 4.4f), HI, D(2.6f, 2.6f, 1.7f), D(13.4f, 2.6f, 1.7f),
                                        D(13.4f, 13.4f, 1.7f), D(2.6f, 13.4f, 1.7f), END };
// Shear: the square (faded) slanted (orange).
static const float I_MT_SHEAR[] = { W(1.0f), A(0.45f), R(1.5f, 3.0f, 10.5f, 13.5f, 0), A(1), W(1.2f), L(6.0f, 0.9f, 12.0f, 0.9f),
                                    PF(3, 14.6f, 0.9f, 12.0f, -0.6f, 12.0f, 2.4f), HI, W(1.8f),
                                    PG(4, 5.5f, 3.0f, 14.5f, 3.0f, 10.5f, 13.5f, 1.5f, 13.5f), END };
// To sphere: a square (faded) rounded into a circle (orange).
static const float I_MT_TO_SPHERE[] = { W(1.2f), A(0.5f), R(2.0f, 2.0f, 14.0f, 14.0f, 0.4f), A(1), HI, W(1.9f), C(8.0f, 8.0f, 5.4f), END };
// Rip region: the faces torn apart at the ripped vertices (orange).
static const float I_HS_RIP[] = { W(1.3f), PL(3, 1.0f, 2.0f, 5.6f, 8.0f, 1.0f, 14.0f), PL(3, 15.0f, 2.0f, 10.4f, 8.0f, 15.0f, 14.0f), HI,
                                  D(5.6f, 8.0f, 2.0f), D(10.4f, 8.0f, 2.0f), END };
// Rip edge: a vertex stretched out along an edge (the new vertex orange).
static const float I_MT_RIP_EDGE[] = { W(1.3f), PL(3, 1.0f, 2.0f, 5.5f, 8.0f, 1.0f, 14.0f), D(5.5f, 8.0f, 1.5f), A(0.6f), W(1.1f),
                                       L(5.5f, 8.0f, 10.5f, 8.0f), A(1), HI, D(13.0f, 8.0f, 2.4f), END };

// --- Normals ------------------------------------------------------------------------------------------------------------
static const float I_MT_NORMALS[] = { W(1.3f), PG(4, 1.0f, 14.6f, 4.4f, 11.4f, 15.0f, 11.4f, 11.6f, 14.6f), HI, W(1.9f),
                                      L(8.0f, 12.4f, 8.0f, 4.2f), PF(3, 8.0f, 0.8f, 10.6f, 4.6f, 5.4f, 4.6f), END };
static const float I_MT_FLIP_NORMALS[] = { W(1.3f), PG(4, 1.0f, 8.8f, 4.4f, 6.2f, 15.0f, 6.2f, 11.6f, 8.8f), A(0.45f), W(1.2f),
                                           L(8.0f, 5.0f, 8.0f, 2.6f), PF(3, 8.0f, 0.2f, 9.8f, 2.8f, 6.2f, 2.8f), A(1), HI, W(1.9f),
                                           L(8.0f, 9.8f, 8.0f, 12.4f), PF(3, 8.0f, 15.6f, 10.4f, 12.0f, 5.6f, 12.0f), END };
static const float I_MT_RECALC_OUT[] = { W(1.4f), C(8.0f, 8.0f, 2.6f), HI, W(1.7f), L(12.0f, 8.0f, 12.6f, 8.0f),
                                         PF(3, 15.4f, 8.0f, 12.4f, 6.0f, 12.4f, 10.0f), L(4.0f, 8.0f, 3.4f, 8.0f),
                                         PF(3, 0.6f, 8.0f, 3.6f, 6.0f, 3.6f, 10.0f), L(8.0f, 12.0f, 8.0f, 12.6f),
                                         PF(3, 8.0f, 15.4f, 6.0f, 12.4f, 10.0f, 12.4f), L(8.0f, 4.0f, 8.0f, 3.4f),
                                         PF(3, 8.0f, 0.6f, 6.0f, 3.6f, 10.0f, 3.6f), END };
static const float I_MT_RECALC_IN[] = { W(1.4f), C(8.0f, 8.0f, 2.3f), HI, W(1.7f), L(15.4f, 8.0f, 13.6f, 8.0f),
                                        PF(3, 11.2f, 8.0f, 14.0f, 6.0f, 14.0f, 10.0f), L(0.6f, 8.0f, 2.4f, 8.0f),
                                        PF(3, 4.8f, 8.0f, 2.0f, 6.0f, 2.0f, 10.0f), L(8.0f, 15.4f, 8.0f, 13.6f),
                                        PF(3, 8.0f, 11.2f, 6.0f, 14.0f, 10.0f, 14.0f), L(8.0f, 0.6f, 8.0f, 2.4f),
                                        PF(3, 8.0f, 4.8f, 6.0f, 2.0f, 10.0f, 2.0f), END };
// Face strength (weighted normals): faces of growing strength, the strongest orange.
static const float I_MT_FACE_STRENGTH[] = { W(1.2f), R(1.5f, 10.0f, 4.5f, 14.5f, 0.3f), R(6.5f, 6.5f, 9.5f, 14.5f, 0.3f), HI,
                                            RF(11.5f, 2.0f, 14.8f, 14.5f, 0.4f), END };
// Shade smooth: a ball with a smooth highlight; shade flat: a polygon with flat facets.
static const float I_MT_SHADE_SMOOTH[] = { W(1.3f), C(8.0f, 8.0f, 6.4f), HI, D(7.6f, 8.4f, 4.2f), ER, D(9.6f, 6.4f, 4.0f), END };
static const float I_MT_SHADE_FLAT[] = { W(1.3f), PG(8, 13.91f, 10.45f, 10.45f, 13.91f, 5.55f, 13.91f, 2.09f, 10.45f, 2.09f, 5.55f, 5.55f,
                                                   2.09f, 10.45f, 2.09f, 13.91f, 5.55f),
                                         HI, PF(4, 4.0f, 10.2f, 6.0f, 12.0f, 9.0f, 10.0f, 6.2f, 7.4f), PF(3, 3.6f, 8.6f, 5.4f, 6.6f, 3.6f, 6.0f),
                                         END };

// --- Marks (seam, sharp) ------------------------------------------------------------------------------------------------
static const float I_MT_SEAM[] = { W(1.2f), R(1.5f, 2.5f, 14.5f, 13.5f, 0.4f), HI, W(2.0f), L(8.0f, 0.8f, 8.0f, 15.2f), W(1.4f),
                                   L(5.6f, 5.0f, 10.4f, 5.0f), L(5.6f, 8.0f, 10.4f, 8.0f), L(5.6f, 11.0f, 10.4f, 11.0f), END };
static const float I_MT_SEAM_CLEAR[] = { W(1.2f), R(1.5f, 2.5f, 14.5f, 13.5f, 0.4f), HI, W(2.0f), L(8.0f, 0.8f, 8.0f, 3.4f),
                                         L(8.0f, 6.6f, 8.0f, 9.4f), L(8.0f, 12.6f, 8.0f, 15.2f), END };
// Sharp: a folded plane, the fold marked (orange); clear: the fold's mark broken.
static const float I_MT_SHARP[] = { W(1.2f), PG(6, 1.0f, 4.0f, 8.0f, 6.5f, 15.0f, 4.0f, 15.0f, 12.0f, 8.0f, 14.8f, 1.0f, 12.0f), HI, W(2.4f),
                                    L(8.0f, 6.5f, 8.0f, 14.8f), END };
static const float I_MT_SHARP_CLEAR[] = { W(1.2f), PG(6, 1.0f, 4.0f, 8.0f, 6.5f, 15.0f, 4.0f, 15.0f, 12.0f, 8.0f, 14.8f, 1.0f, 12.0f), HI,
                                          W(2.2f), L(8.0f, 7.4f, 8.0f, 7.6f), L(8.0f, 10.6f, 8.0f, 10.8f), L(8.0f, 13.8f, 8.0f, 14.0f),
                                          END };

// --- Separate -----------------------------------------------------------------------------------------------------------
static const float I_MT_SEP_SELECTED[] = { W(1.3f), R(1.0f, 6.5f, 9.5f, 15.0f, 0.4f), A(0.6f), W(1.1f), L(8.2f, 7.8f, 10.0f, 6.0f), A(1),
                                           HI, RF(10.0f, 1.0f, 15.0f, 6.0f, 0.4f), END };
static const float I_MT_SEP_MATERIAL[] = { W(1.3f), AR(7.0f, 8.0f, 6.2f, 90, 270), L(7.0f, 1.8f, 7.0f, 14.2f), HI, D(9.0f, 8.0f, 6.2f), ER,
                                           RF(0.0f, 0.0f, 9.0f, 16.0f, 0), END };
static const float I_MT_SEP_LOOSE[] = { W(1.3f), C(4.2f, 4.2f, 2.8f), PG(3, 1.2f, 14.8f, 4.4f, 9.0f, 7.6f, 14.8f), HI,
                                        RF(9.8f, 9.4f, 14.8f, 14.4f, 0.4f), PF(4, 12.3f, 1.0f, 15.0f, 3.7f, 12.3f, 6.4f, 9.6f, 3.7f), END };

// --- Selecting ----------------------------------------------------------------------------------------------------------
static const float I_MT_SEL_MORE[] = { W(1.2f), PF(3, 8.0f, 0.4f, 10.4f, 2.8f, 5.6f, 2.8f), PF(3, 8.0f, 15.6f, 5.6f, 13.2f, 10.4f, 13.2f),
                                       PF(3, 0.4f, 8.0f, 2.8f, 5.6f, 2.8f, 10.4f), PF(3, 15.6f, 8.0f, 13.2f, 10.4f, 13.2f, 5.6f), HI,
                                       RF(4.6f, 4.6f, 11.4f, 11.4f, 0.5f), END };
static const float I_MT_SEL_LESS[] = { W(1.2f), PF(3, 8.0f, 4.2f, 10.6f, 1.2f, 5.4f, 1.2f), PF(3, 8.0f, 11.8f, 5.4f, 14.8f, 10.6f, 14.8f),
                                       PF(3, 4.2f, 8.0f, 1.2f, 5.4f, 1.2f, 10.6f), PF(3, 11.8f, 8.0f, 14.8f, 10.6f, 14.8f, 5.4f), HI,
                                       RF(5.9f, 5.9f, 10.1f, 10.1f, 0.4f), END };
// Linked: the faces joined to the picked one (orange), a loose piece apart.
static const float I_MT_SEL_LINKED[] = { W(1.2f), R(10.0f, 1.0f, 15.0f, 6.0f, 0.3f), HI,
                                         PF(6, 1.0f, 3.0f, 7.6f, 3.0f, 7.6f, 8.6f, 15.0f, 8.6f, 15.0f, 15.0f, 1.0f, 15.0f), ER, W(0.9f),
                                         L(1.0f, 8.6f, 7.6f, 8.6f), L(7.6f, 8.6f, 7.6f, 15.0f), L(11.3f, 8.6f, 11.3f, 15.0f), END };
// Sharp edges: a box, its sharp edges orange.
static const float I_MT_SEL_SHARP[] = { W(1.2f), R(1.5f, 5.5f, 10.5f, 14.5f, 0), PL(3, 1.5f, 5.5f, 5.5f, 1.5f, 14.5f, 1.5f),
                                        PL(2, 14.5f, 1.5f, 14.5f, 10.5f), L(14.5f, 10.5f, 10.5f, 14.5f), HI, W(2.2f),
                                        L(2.6f, 5.5f, 10.5f, 5.5f), L(10.5f, 5.5f, 14.0f, 2.0f), L(10.5f, 5.5f, 10.5f, 13.4f), END };
// Flat faces: a flat region (orange, its faces) beside a tilted face.
static const float I_MT_SEL_FLAT[] = { W(1.2f), PG(4, 11.0f, 6.0f, 15.0f, 2.0f, 15.0f, 11.0f, 11.0f, 15.0f), HI,
                                       RF(1.0f, 6.0f, 9.6f, 15.0f, 0.3f), ER, W(0.9f), L(5.3f, 6.0f, 5.3f, 15.0f), L(1.0f, 10.5f, 9.6f, 10.5f),
                                       END };
// Checker deselect: every other face kept (orange).
static const float I_MT_SEL_CHECKER[] = { W(1.1f), R(6.2f, 1.5f, 9.8f, 5.1f, 0.2f), R(1.5f, 6.2f, 5.1f, 9.8f, 0.2f),
                                          R(10.9f, 6.2f, 14.5f, 9.8f, 0.2f), R(6.2f, 10.9f, 9.8f, 14.5f, 0.2f), HI,
                                          RF(1.0f, 1.0f, 5.4f, 5.4f, 0.3f), RF(10.6f, 1.0f, 15.0f, 5.4f, 0.3f), RF(5.8f, 5.8f, 10.2f, 10.2f, 0.3f),
                                          RF(1.0f, 10.6f, 5.4f, 15.0f, 0.3f), RF(10.6f, 10.6f, 15.0f, 15.0f, 0.3f), END };
// Select similar: two alike faces (orange), the different ones left.
static const float I_MT_SEL_SIMILAR[] = { W(1.2f), R(9.5f, 1.5f, 14.5f, 6.5f, 0.3f), C(4.5f, 11.5f, 2.9f), HI,
                                          PF(3, 1.0f, 7.0f, 4.2f, 1.0f, 7.4f, 7.0f), PF(3, 8.6f, 15.0f, 11.8f, 9.0f, 15.0f, 15.0f), END };
// Loops: an edge loop and an edge ring of a grid (orange).
static const float I_MT_SEL_LOOP[] = { W(1.1f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.3f), L(5.83f, 1.5f, 5.83f, 14.5f), L(10.17f, 1.5f, 10.17f, 14.5f),
                                       L(1.5f, 4.6f, 14.5f, 4.6f), L(1.5f, 11.4f, 14.5f, 11.4f), HI, W(2.3f), L(1.5f, 8.0f, 14.5f, 8.0f),
                                       END };
static const float I_MT_SEL_RING[] = { W(1.1f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.3f), L(1.5f, 5.83f, 14.5f, 5.83f), L(1.5f, 10.17f, 14.5f, 10.17f),
                                       HI, W(2.3f), L(1.5f, 6.9f, 1.5f, 9.1f), L(5.83f, 6.6f, 5.83f, 9.4f), L(10.17f, 6.6f, 10.17f, 9.4f),
                                       L(14.5f, 6.9f, 14.5f, 9.1f), END };
// Region inside a loop: the loop and what it encloses (orange).
static const float I_MT_SEL_REGION[] = { W(1.4f), C(8.0f, 8.0f, 6.4f), HI, D(8.0f, 8.0f, 4.0f), END };
// Boundary loop: a region (faded) and its border (orange).
static const float I_MT_SEL_BOUNDARY[] = { A(0.3f), RF(4.0f, 4.0f, 12.0f, 12.0f, 0.4f), A(1), W(1.0f), A(0.5f), L(8.0f, 4.0f, 8.0f, 12.0f),
                                           L(4.0f, 8.0f, 12.0f, 8.0f), A(1), HI, W(2.2f), R(1.8f, 1.8f, 14.2f, 14.2f, 0.4f), END };

// --- Merge and join -----------------------------------------------------------------------------------------------------
// Merge (the menu): two vertices running into one (orange).
static const float I_MERGE[] = { W(1.3f), L(2.5f, 2.5f, 7.0f, 8.6f), L(13.5f, 2.5f, 9.0f, 8.6f), D(2.5f, 2.5f, 1.6f), D(13.5f, 2.5f, 1.6f), HI,
                                 D(8.0f, 11.6f, 2.8f), END };
static const float I_MT_MERGE_CENTER[] = { W(1.2f), D(1.8f, 8.0f, 1.4f), D(14.2f, 8.0f, 1.4f), PF(3, 5.3f, 8.0f, 3.4f, 5.9f, 3.4f, 10.1f),
                                           PF(3, 10.7f, 8.0f, 12.6f, 5.9f, 12.6f, 10.1f), HI, D(8.0f, 8.0f, 2.2f), END };
// At the cursor: the vertices go to the 3D cursor (its ring), where the merged one lands (orange).
static const float I_MT_MERGE_CURSOR[] = { W(1.2f), D(2.2f, 2.8f, 1.3f), D(6.4f, 1.6f, 1.3f), A(0.6f), L(4.4f, 3.6f, 7.4f, 6.6f), A(1),
                                           C(10.4f, 10.4f, 4.0f), L(10.4f, 4.6f, 10.4f, 5.6f), L(10.4f, 15.2f, 10.4f, 16.0f),
                                           L(4.6f, 10.4f, 5.6f, 10.4f), L(15.2f, 10.4f, 16.0f, 10.4f), HI, D(10.4f, 10.4f, 1.9f), END };
// Collapse: a face shrinking to its middle vertex (orange).
static const float I_MT_MERGE_COLLAPSE[] = { W(1.0f), A(0.5f), PG(3, 8.0f, 1.0f, 15.0f, 14.0f, 1.0f, 14.0f), A(1), W(1.2f),
                                             L(8.0f, 2.6f, 8.0f, 6.0f), L(13.6f, 13.2f, 10.6f, 11.2f), L(2.4f, 13.2f, 5.4f, 11.2f), HI,
                                             D(8.0f, 9.6f, 2.2f), END };
// At first / at last: the vertices go to the first or the last clicked (orange).
static const float I_MT_MERGE_FIRST[] = { W(1.3f), D(13.6f, 8.0f, 1.6f), L(11.6f, 8.0f, 8.6f, 8.0f), PF(3, 6.0f, 8.0f, 8.8f, 5.8f, 8.8f, 10.2f),
                                          W(1.0f), L(1.2f, 3.0f, 1.2f, 13.0f), HI, D(3.8f, 8.0f, 2.2f), END };
static const float I_MT_MERGE_LAST[] = { W(1.3f), D(2.4f, 8.0f, 1.6f), L(4.4f, 8.0f, 7.4f, 8.0f), PF(3, 10.0f, 8.0f, 7.2f, 5.8f, 7.2f, 10.2f),
                                         W(1.0f), L(14.8f, 3.0f, 14.8f, 13.0f), HI, D(12.2f, 8.0f, 2.2f), END };
// By distance: the vertices closer than a radius (faded circle) join (orange).
static const float I_MT_MERGE_DISTANCE[] = { W(1.0f), A(0.55f), C(8.0f, 8.0f, 6.6f), A(1), D(14.6f, 13.6f, 1.2f), D(1.6f, 14.0f, 1.2f), HI,
                                             D(6.4f, 6.8f, 1.7f), D(9.8f, 7.2f, 1.7f), D(8.0f, 10.0f, 1.7f), END };
// By distance, interactive: the radius dragged with the mouse.
static const float I_MT_MERGE_DIST_LIVE[] = { W(1.0f), A(0.55f), C(6.6f, 9.4f, 5.6f), A(1), W(1.3f), L(9.6f, 6.4f, 12.0f, 4.0f),
                                              PF(3, 15.2f, 0.8f, 10.6f, 2.6f, 13.4f, 5.4f), HI, D(5.4f, 8.6f, 1.6f), D(8.2f, 9.2f, 1.6f),
                                              D(6.4f, 11.6f, 1.6f), END };
// Auto Merge: a vertex (orange) dropped onto the surface joins what it falls on.
static const float I_AUTOMERGE[] = { W(1.3f), L(8.0f, 7.6f, 8.0f, 9.6f), PF(3, 5.6f, 9.6f, 10.4f, 9.6f, 8.0f, 12.2f),
                                     RF(1.5f, 13.0f, 14.5f, 14.8f, 0.5f), HI, D(8.0f, 4.0f, 2.6f), END };
// Join objects: a second object going into the active one (orange).
static const float I_MT_JOIN[] = { W(1.3f), C(12.0f, 4.0f, 2.8f), A(0.6f), W(1.1f), L(9.8f, 6.2f, 8.8f, 7.2f), A(1), HI,
                                   RF(1.0f, 7.0f, 9.0f, 15.0f, 0.6f), END };
// Merge meshes: two pieces welded along the seam where they meet (orange).
static const float I_MT_MERGE_MESHES[] = { W(1.3f), C(5.2f, 8.0f, 4.6f), C(10.8f, 8.0f, 4.6f), HI, W(2.4f), L(8.0f, 3.6f, 8.0f, 12.4f), END };

// --- Booleans (the active object a square, the other a circle; the result orange) -------------------------------------
static const float I_MT_BOOL_DIFF[] = { W(1.2f), R(1.0f, 4.0f, 11.5f, 15.0f, 0.4f), A(0.55f), C(11.0f, 5.0f, 4.6f), A(1), HI,
                                        RF(2.5f, 5.5f, 10.0f, 13.5f, 0.3f), ER, D(11.0f, 5.0f, 6.0f), END };
static const float I_MT_BOOL_UNION[] = { W(1.2f), R(1.0f, 4.0f, 11.5f, 15.0f, 0.4f), C(11.0f, 5.0f, 4.6f), HI,
                                         RF(2.5f, 5.5f, 10.0f, 13.5f, 0.3f), D(11.0f, 5.0f, 3.1f), END };
static const float I_MT_BOOL_INTERSECT[] = { W(1.2f), R(1.0f, 4.0f, 11.5f, 15.0f, 0.4f), C(10.0f, 6.0f, 5.6f), HI, D(10.0f, 6.0f, 4.1f),
                                             ER, RF(0.0f, 0.0f, 16.0f, 5.5f, 0), RF(10.0f, 0.0f, 16.0f, 16.0f, 0), END };
// Slice: the cut piece and the rest, both kept (orange), apart.
static const float I_MT_BOOL_SLICE[] = { W(1.2f), R(1.0f, 4.0f, 11.5f, 15.0f, 0.4f), HI, RF(2.5f, 5.5f, 10.0f, 13.5f, 0.3f), D(11.0f, 5.0f, 3.4f),
                                         ER, W(1.5f), C(11.0f, 5.0f, 4.6f), RF(10.0f, 0.0f, 16.0f, 3.0f, 0), END };
// Drawn cut (BoxCutter): a box with a notch cut out of its corner (orange).
static const float I_MT_BOXCUT[] = { W(1.2f), R(1.5f, 5.5f, 10.5f, 14.5f, 0), PL(3, 1.5f, 5.5f, 5.5f, 1.5f, 14.5f, 1.5f),
                                     PL(3, 14.5f, 1.5f, 14.5f, 10.5f, 10.5f, 14.5f), L(10.5f, 5.5f, 14.5f, 1.5f), HI,
                                     RF(6.6f, 6.0f, 11.4f, 10.4f, 0.3f), END };

// --- Quick modifiers ----------------------------------------------------------------------------------------------------
// Mirror: one half (outline) and its mirrored copy (orange) across the axis.
static const float I_MT_MOD_MIRROR[] = { W(1.3f), PL(4, 7.0f, 1.5f, 3.0f, 2.5f, 1.5f, 8.0f, 7.0f, 14.5f), W(1.0f), A(0.6f),
                                         L(8.0f, 0.5f, 8.0f, 2.5f), L(8.0f, 4.5f, 8.0f, 6.5f), L(8.0f, 8.5f, 8.0f, 10.5f),
                                         L(8.0f, 12.5f, 8.0f, 14.5f), A(1), HI, PF(4, 9.0f, 1.5f, 13.0f, 2.5f, 14.5f, 8.0f, 9.0f, 14.5f), END };
// Bevel modifier: every corner rounded, two of them orange.
static const float I_MT_MOD_BEVEL[] = { W(1.3f), R(2.0f, 2.0f, 14.0f, 14.0f, 4.5f), HI, W(2.4f), AR(6.5f, 6.5f, 4.5f, 180, 270),
                                        AR(9.5f, 9.5f, 4.5f, 0, 90), END };
// Solidify: a thin surface given a thickness (orange shell).
static const float I_MT_MOD_SOLIDIFY[] = { W(1.3f), PL(4, 1.0f, 4.0f, 5.5f, 2.6f, 10.5f, 2.6f, 15.0f, 4.0f), HI,
                                           PF(8, 1.0f, 6.6f, 5.5f, 5.2f, 10.5f, 5.2f, 15.0f, 6.6f, 15.0f, 12.0f, 10.5f, 10.6f, 5.5f, 10.6f,
                                              1.0f, 12.0f),
                                           END };
// Array: an object and its copies in a row (orange).
static const float I_MT_MOD_ARRAY[] = { W(1.4f), R(0.8f, 5.0f, 5.2f, 11.0f, 0.4f), HI, W(1.6f), R(6.0f, 5.0f, 10.0f, 11.0f, 0.4f),
                                        R(11.0f, 5.0f, 15.2f, 11.0f, 0.4f), END };
// Subdivision Surface: the cage (faded square) and the smooth surface inside it (orange).
static const float I_MT_MOD_SUBSURF[] = { W(1.1f), A(0.65f), R(1.5f, 1.5f, 14.5f, 14.5f, 0), D(1.5f, 1.5f, 1.2f), D(14.5f, 1.5f, 1.2f),
                                          D(14.5f, 14.5f, 1.2f), D(1.5f, 14.5f, 1.2f), A(1), HI, W(2.0f), R(4.4f, 4.4f, 11.6f, 11.6f, 3.2f),
                                          END };
// Weighted Normal: a profile with a chamfer; the normals of the big face all straight up (orange).
static const float I_MT_MOD_WNORMAL[] = { W(1.3f), PL(4, 0.8f, 15.0f, 0.8f, 11.0f, 11.0f, 11.0f, 15.2f, 6.8f), HI, W(1.6f),
                                          L(3.0f, 9.6f, 3.0f, 5.6f), PF(3, 3.0f, 3.0f, 4.8f, 5.8f, 1.2f, 5.8f), L(8.4f, 9.6f, 8.4f, 5.6f),
                                          PF(3, 8.4f, 3.0f, 10.2f, 5.8f, 6.6f, 5.8f), END };

// --- Snapping -----------------------------------------------------------------------------------------------------------
static const float I_HS_SNAP[] = { W(2.4f), AR(8.0f, 7.5f, 4.6f, 180, 360), L(3.4f, 7.5f, 3.4f, 10.2f), L(12.6f, 7.5f, 12.6f, 10.2f), HI,
                                   RF(1.9f, 11.6f, 4.9f, 14.6f, 0.3f), RF(11.1f, 11.6f, 14.1f, 14.6f, 0.3f), END };

// --- Retopology ---------------------------------------------------------------------------------------------------------
static const float I_RT_DRAW[] = { W(1.3f), PG(4, 1.5f, 5.0f, 8.5f, 2.0f, 10.5f, 9.0f, 3.0f, 11.5f), W(1.8f), L(10.6f, 14.6f, 15.2f, 10.0f),
                                   PF(3, 8.2f, 15.6f, 9.0f, 13.0f, 10.9f, 14.9f), HI, D(1.5f, 5.0f, 1.6f), D(8.5f, 2.0f, 1.6f),
                                   D(10.5f, 9.0f, 1.6f), D(3.0f, 11.5f, 1.6f), END };
// Strips: a band of quads laid along a stroke (the faces orange).
static const float I_RT_STRIPS[] = { W(1.2f), PL(4, 1.0f, 5.0f, 5.5f, 2.5f, 10.5f, 2.5f, 15.0f, 5.0f),
                                     PL(4, 1.0f, 12.0f, 5.5f, 9.5f, 10.5f, 9.5f, 15.0f, 12.0f), HI,
                                     PF(8, 1.6f, 6.7f, 5.8f, 4.4f, 10.2f, 4.4f, 14.4f, 6.7f, 14.4f, 10.3f, 10.2f, 7.6f, 5.8f, 7.6f, 1.6f, 10.3f),
                                     ER, W(0.9f), L(5.5f, 3.0f, 5.5f, 9.0f), L(10.5f, 3.0f, 10.5f, 9.0f), END };
// Contours: the rings (orange) laid around a cylinder.
static const float I_RT_CONTOURS[] = { W(1.1f), A(0.55f), L(2.5f, 1.0f, 2.5f, 15.0f), L(13.5f, 1.0f, 13.5f, 15.0f), A(1), W(1.0f),
                                       L(8.0f, 6.6f, 8.0f, 9.4f), HI, W(1.6f), E(8.0f, 4.6f, 5.5f, 1.8f), E(8.0f, 11.4f, 5.5f, 1.8f), END };
// Strokes: a stroke drawn on the surface (orange) with its new vertices.
static const float I_RT_STROKES[] = { W(1.0f), A(0.5f), PL(3, 1.0f, 14.6f, 8.0f, 13.2f, 15.0f, 14.6f), A(1), HI, W(1.5f),
                                      PL(5, 1.0f, 10.0f, 4.5f, 4.5f, 8.0f, 9.0f, 11.5f, 3.5f, 15.0f, 8.0f), D(1.0f, 10.0f, 1.3f),
                                      D(4.5f, 4.5f, 1.3f), D(8.0f, 9.0f, 1.3f), D(11.5f, 3.5f, 1.3f), D(15.0f, 8.0f, 1.3f), END };
// Tweak: the brush and the vertex under it dragged (orange).
static const float I_RT_TWEAK[] = { W(1.1f), A(0.6f), C(8.0f, 8.0f, 6.6f), A(1), W(1.5f), L(7.0f, 9.0f, 10.2f, 5.8f),
                                    PF(3, 12.6f, 3.4f, 12.2f, 7.8f, 8.2f, 3.8f), HI, D(5.0f, 11.0f, 2.0f), END };
// Relax brush: the brush and the vertices under it evened out (orange).
static const float I_RT_RELAX[] = { W(1.1f), A(0.6f), C(8.0f, 8.0f, 6.6f), W(1.0f), R(4.8f, 4.8f, 11.2f, 11.2f, 0), A(1), HI,
                                    D(4.8f, 4.8f, 1.4f), D(11.2f, 4.8f, 1.4f), D(4.8f, 11.2f, 1.4f), D(11.2f, 11.2f, 1.4f),
                                    D(8.0f, 8.0f, 1.4f), END };
// Guides: a guide curve with its direction (orange) over the surface.
static const float I_RT_GUIDE[] = { W(1.0f), A(0.5f), L(1.0f, 15.0f, 15.0f, 15.0f), A(1), HI, W(1.7f),
                                    PL(4, 1.5f, 12.6f, 5.0f, 6.0f, 10.0f, 9.0f, 12.6f, 4.4f), PF(3, 14.6f, 1.0f, 14.6f, 5.8f, 10.8f, 3.4f),
                                    END };
// Patch: a hole's border (hexagon) and the quads that fill it (orange).
static const float I_RT_PATCH[] = { W(1.3f), PG(6, 8.0f, 1.0f, 14.5f, 4.6f, 14.5f, 11.4f, 8.0f, 15.0f, 1.5f, 11.4f, 1.5f, 4.6f), HI,
                                    W(1.3f), L(8.0f, 3.6f, 8.0f, 12.4f), L(3.8f, 6.0f, 12.2f, 10.0f), L(3.8f, 10.0f, 12.2f, 6.0f), END };
// Automatic retopology: a quad grid and the spark that makes it (orange).
static const float I_RT_AUTO[] = { W(1.1f), R(1.0f, 4.5f, 11.5f, 15.0f, 0.4f), L(4.5f, 4.5f, 4.5f, 15.0f), L(8.0f, 4.5f, 8.0f, 15.0f),
                                   L(1.0f, 8.0f, 11.5f, 8.0f), L(1.0f, 11.5f, 11.5f, 11.5f), HI,
                                   PF(8, 12.8f, 0.2f, 13.7f, 2.3f, 15.8f, 3.2f, 13.7f, 4.1f, 12.8f, 6.2f, 11.9f, 4.1f, 9.8f, 3.2f, 11.9f, 2.3f),
                                   END };
// Project: a vertex (orange) brought down onto the surface.
static const float I_RT_PROJECT[] = { W(1.4f), AR(8.0f, 21.0f, 10.0f, 222, 318), W(1.3f), L(8.0f, 1.0f, 8.0f, 4.6f),
                                      PF(3, 8.0f, 7.4f, 5.8f, 4.4f, 10.2f, 4.4f), HI, D(8.0f, 11.0f, 2.2f), END };
// Relax the selection: vertices evened out along the surface (orange).
static const float I_RT_RELAX_SEL[] = { W(1.3f), AR(8.0f, 20.0f, 11.0f, 225, 315), A(0.5f), W(1.0f), L(1.0f, 4.0f, 15.0f, 4.0f),
                                        L(1.0f, 2.6f, 1.0f, 5.4f), L(15.0f, 2.6f, 15.0f, 5.4f), A(1), HI, D(2.6f, 11.4f, 1.6f),
                                        D(5.3f, 9.8f, 1.6f), D(8.0f, 9.0f, 1.6f), D(10.7f, 9.8f, 1.6f), D(13.4f, 11.4f, 1.6f), END };
// Mirror X of the retopology: the left half of the grid, the axis, the mirrored half (orange).
static const float I_RT_MIRROR[] = { W(1.2f), R(1.0f, 3.0f, 6.6f, 13.0f, 0.2f), L(1.0f, 8.0f, 6.6f, 8.0f), A(0.6f), W(1.0f),
                                     L(8.0f, 1.0f, 8.0f, 3.0f), L(8.0f, 5.0f, 8.0f, 7.0f), L(8.0f, 9.0f, 8.0f, 11.0f),
                                     L(8.0f, 13.0f, 8.0f, 15.0f), A(1), HI, W(1.5f), R(9.4f, 3.0f, 15.0f, 13.0f, 0.2f),
                                     L(9.4f, 8.0f, 15.0f, 8.0f), END };

// --- Mesh primitives (the Add menu): line drawings, one face or rim orange --------------------------------------------
static const float I_PRIM_PLANE[] = { W(1.3f), PG(4, 1.0f, 12.0f, 5.0f, 4.0f, 15.0f, 4.0f, 11.0f, 12.0f), HI,
                                      PF(4, 3.6f, 10.6f, 6.0f, 5.4f, 12.4f, 5.4f, 10.0f, 10.6f), END };
static const float I_PRIM_CUBE[] = { W(1.2f), R(1.5f, 5.5f, 10.5f, 14.5f, 0), PL(4, 1.5f, 5.5f, 5.5f, 1.5f, 14.5f, 1.5f, 10.5f, 5.5f),
                                     PL(3, 14.5f, 1.5f, 14.5f, 10.5f, 10.5f, 14.5f), HI, PF(4, 4.3f, 4.5f, 6.1f, 2.7f, 11.7f, 2.7f, 9.9f, 4.5f),
                                     END };
static const float I_PRIM_UVSPHERE[] = { W(1.2f), C(8.0f, 8.0f, 6.3f), E(8.0f, 8.0f, 2.8f, 6.3f), HI, W(1.7f), E(8.0f, 8.0f, 6.3f, 2.3f), END };
static const float I_PRIM_ICOSPHERE[] = { W(1.1f), PG(6, 8.0f, 1.5f, 13.6f, 4.75f, 13.6f, 11.25f, 8.0f, 14.5f, 2.4f, 11.25f, 2.4f, 4.75f),
                                          L(4.9f, 6.3f, 8.0f, 1.5f), L(11.1f, 6.3f, 8.0f, 1.5f), L(4.9f, 6.3f, 2.4f, 4.75f),
                                          L(11.1f, 6.3f, 13.6f, 4.75f), L(11.1f, 6.3f, 13.6f, 11.25f), L(4.9f, 6.3f, 2.4f, 11.25f),
                                          L(8.0f, 11.5f, 2.4f, 11.25f), L(8.0f, 11.5f, 13.6f, 11.25f), L(8.0f, 11.5f, 8.0f, 14.5f),
                                          PG(3, 4.9f, 6.3f, 11.1f, 6.3f, 8.0f, 11.5f), HI, PF(3, 6.3f, 7.1f, 9.7f, 7.1f, 8.0f, 9.9f), END };
static const float I_PRIM_CYLINDER[] = { W(1.2f), L(2.5f, 3.6f, 2.5f, 12.4f), L(13.5f, 3.6f, 13.5f, 12.4f),
                                         PL(7, 2.5f, 12.4f, 3.5f, 13.55f, 5.0f, 14.08f, 8.0f, 14.4f, 11.0f, 14.08f, 12.5f, 13.55f, 13.5f, 12.4f),
                                         A(0.4f), E(8.0f, 12.4f, 5.5f, 2.0f), A(1), HI, W(1.7f), E(8.0f, 3.6f, 5.5f, 2.0f), END };
static const float I_PRIM_CONE[] = { W(1.2f), L(8.0f, 1.5f, 2.5f, 11.6f), L(8.0f, 1.5f, 13.5f, 11.6f), HI, W(1.7f), E(8.0f, 12.4f, 5.6f, 2.1f),
                                     END };
static const float I_PRIM_TORUS[] = { W(1.3f), E(8.0f, 8.3f, 6.6f, 4.4f), A(0.45f), AR(8.0f, 13.0f, 6.0f, 230, 310), A(1), HI, W(1.7f),
                                      E(8.0f, 7.6f, 2.9f, 1.4f), END };

// --- The new tools of the modeling review (MR-C, MR-D) ------------------------------------------------------------------
// Multi-Cut: a cut across the face from edge to edge (orange, with its new vertices), a loop insert faded.
static const float I_MT_MULTICUT[] = { W(1.2f), R(1.5f, 1.5f, 14.5f, 14.5f, 0.4f), A(0.5f), W(1.0f), L(8.0f, 1.5f, 8.0f, 4.0f),
                                       L(8.0f, 12.0f, 8.0f, 14.5f), A(1), HI, W(1.8f), L(1.5f, 10.5f, 14.5f, 5.5f), D(1.5f, 10.5f, 1.9f),
                                       D(14.5f, 5.5f, 1.9f), END };
// Close hole: the mouse over a hole; the face that closes it (orange).
static const float I_MT_CLOSE_HOLE[] = { W(1.2f), PG(6, 1.5f, 5.5f, 6.0f, 1.5f, 11.5f, 2.5f, 13.0f, 7.5f, 9.0f, 11.5f, 3.0f, 11.0f),
                                         PF(7, 10.0f, 8.4f, 10.0f, 15.6f, 11.6f, 14.0f, 12.8f, 16.0f, 14.2f, 15.4f, 13.0f, 13.4f, 15.2f, 13.4f),
                                         HI, PF(6, 4.0f, 6.0f, 6.6f, 3.8f, 10.0f, 4.5f, 10.8f, 7.3f, 8.4f, 9.4f, 4.6f, 9.0f), END };
// Stitch and sew: two open borders (with their vertices) sewn together (orange stitches).
static const float I_MT_STITCH[] = { W(1.3f), PL(3, 2.4f, 1.0f, 3.4f, 8.0f, 2.4f, 15.0f), PL(3, 13.6f, 1.0f, 12.6f, 8.0f, 13.6f, 15.0f), HI,
                                     W(1.4f), PL(6, 4.6f, 2.8f, 11.4f, 4.4f, 4.6f, 6.4f, 11.4f, 9.6f, 4.6f, 11.6f, 11.4f, 13.2f), END };
// Target Weld: a vertex (orange) dragged onto the target.
static const float I_MT_TARGET_WELD[] = { W(1.2f), C(11.8f, 4.2f, 3.2f), L(11.8f, 0.2f, 11.8f, 1.6f), L(15.8f, 4.2f, 14.4f, 4.2f),
                                          L(11.8f, 8.2f, 11.8f, 6.8f), L(7.8f, 4.2f, 9.2f, 4.2f), D(11.8f, 4.2f, 0.9f), W(1.3f),
                                          L(5.6f, 10.4f, 7.6f, 8.4f), PF(3, 9.6f, 6.4f, 8.8f, 9.6f, 6.4f, 7.2f), HI, D(3.6f, 12.4f, 2.4f), END };
// Connect: new edges (base) between two selected edges (orange).
static const float I_MT_CONNECT[] = { W(1.3f), L(3.0f, 5.5f, 13.0f, 5.5f), L(3.0f, 10.5f, 13.0f, 10.5f), W(1.0f), A(0.5f),
                                      L(1.6f, 1.5f, 14.4f, 1.5f), L(1.6f, 14.5f, 14.4f, 14.5f), A(1), HI, W(2.2f),
                                      L(2.0f, 1.5f, 2.0f, 14.5f), L(14.0f, 1.5f, 14.0f, 14.5f), END };
// Smart Extrude: a block (orange) pushed into the body cuts it (inward), the arrow down.
static const float I_MT_SMART_EXTRUDE[] = { W(1.3f), L(0.8f, 7.0f, 15.2f, 7.0f), L(0.8f, 15.0f, 15.2f, 15.0f), L(8.0f, 0.6f, 8.0f, 2.6f),
                                            PF(3, 8.0f, 5.4f, 5.8f, 2.4f, 10.2f, 2.4f), HI, RF(4.6f, 7.0f, 11.4f, 12.4f, 0.4f), END };
// Quad Chamfer: the chamfer as a band of quads (orange, its rungs).
static const float I_MT_QUAD_CHAMFER[] = { W(1.3f), L(2.0f, 15.0f, 2.0f, 11.6f), L(11.6f, 2.0f, 15.0f, 2.0f), HI,
                                           PF(4, 2.0f, 9.6f, 9.6f, 2.0f, 12.0f, 4.4f, 4.4f, 12.0f), ER, W(0.9f), L(3.8f, 7.8f, 6.2f, 10.2f),
                                           L(5.8f, 5.8f, 8.2f, 8.2f), L(7.8f, 3.8f, 10.2f, 6.2f), END };
// Unbevel: the chamfer (faded) taken back to the sharp corner (orange).
static const float I_MT_UNBEVEL[] = { W(1.3f), L(2.0f, 15.0f, 2.0f, 10.0f), L(10.0f, 2.0f, 15.0f, 2.0f), A(0.5f), W(1.1f),
                                      L(3.4f, 9.4f, 9.4f, 3.4f), A(1), W(1.2f), L(5.2f, 5.2f, 4.0f, 4.0f), HI, W(2.2f),
                                      PL(3, 2.0f, 8.4f, 2.0f, 2.0f, 8.4f, 2.0f), END };
// Chamfer to fillet: the straight chamfer (faded) turned into a round (orange).
static const float I_MT_FILLET[] = { W(1.3f), L(2.0f, 15.0f, 2.0f, 9.5f), L(9.5f, 2.0f, 15.0f, 2.0f), A(0.45f), W(1.0f),
                                     L(2.0f, 9.5f, 9.5f, 2.0f), A(1), HI, W(2.2f), AR(9.5f, 9.5f, 7.5f, 180, 270), END };
// Press Pull: a box's face (orange) pushed in or pulled out (double arrow).
static const float I_MT_PRESS_PULL[] = { W(1.2f), R(1.0f, 7.5f, 9.0f, 15.0f, 0), PL(3, 9.0f, 15.0f, 11.6f, 12.4f, 11.6f, 5.0f), W(1.3f),
                                         L(14.6f, 4.0f, 14.6f, 12.0f), PF(3, 14.6f, 0.8f, 16.0f, 3.6f, 13.2f, 3.6f),
                                         PF(3, 14.6f, 15.2f, 13.2f, 12.4f, 16.0f, 12.4f), HI,
                                         PF(4, 1.0f, 7.5f, 3.6f, 4.9f, 11.6f, 4.9f, 9.0f, 7.5f), END };
// Linear falloff: the strength fading along a line (orange ramp) between its two handles.
static const float I_MT_FALLOFF_LINEAR[] = { W(1.2f), L(1.5f, 2.2f, 14.5f, 2.2f), D(1.5f, 2.2f, 1.4f), D(14.5f, 2.2f, 1.4f), HI,
                                             PF(3, 1.0f, 15.0f, 15.0f, 15.0f, 1.0f, 5.4f), END };
// Radial falloff: the strength fading out from a center (orange rings).
static const float I_MT_FALLOFF_RADIAL[] = { W(1.2f), L(8.0f, 0.2f, 8.0f, 1.4f), L(8.0f, 14.6f, 8.0f, 15.8f), L(0.2f, 8.0f, 1.4f, 8.0f),
                                             L(14.6f, 8.0f, 15.8f, 8.0f), HI, D(8.0f, 8.0f, 2.2f), A(0.7f), W(1.5f), C(8.0f, 8.0f, 4.3f),
                                             A(0.4f), W(1.3f), C(8.0f, 8.0f, 6.3f), END };
// Twist: a column turned around its axis (orange twisted body) and the turn arrow.
static const float I_MT_TWIST[] = { W(1.3f), AR(8.0f, 7.0f, 5.0f, 210, 330), PF(3, 13.4f, 6.4f, 13.7f, 3.6f, 11.0f, 5.0f), HI,
                                    PF(4, 3.5f, 8.0f, 12.5f, 8.0f, 3.5f, 15.2f, 12.5f, 15.2f), END };
// Taper: a box (faded) narrowed at one end (orange).
static const float I_MT_TAPER[] = { W(1.0f), A(0.45f), R(1.5f, 2.0f, 14.5f, 14.0f, 0), A(1), W(1.3f), L(1.5f, 0.6f, 3.6f, 0.6f),
                                    L(14.5f, 0.6f, 12.4f, 0.6f), HI, W(1.8f), PG(4, 5.0f, 2.0f, 11.0f, 2.0f, 14.5f, 14.0f, 1.5f, 14.0f), END };
// Action center: the center of the transform put on an element with a click (orange target).
static const float I_MT_ACTION_CENTER[] = { W(1.2f), R(1.0f, 1.0f, 11.0f, 11.0f, 0.4f), W(1.1f), L(11.0f, 5.6f, 11.0f, 7.2f),
                                            L(11.0f, 14.8f, 11.0f, 16.0f), L(5.6f, 11.0f, 7.2f, 11.0f), L(14.8f, 11.0f, 16.0f, 11.0f), HI,
                                            W(1.5f), C(11.0f, 11.0f, 2.6f), D(11.0f, 11.0f, 1.0f), END };
// Pie menu: a ring of choices around the mouse, one picked (orange).
static const float I_MT_PIE[] = { W(1.2f), C(8.0f, 8.0f, 6.6f), C(8.0f, 8.0f, 2.6f), L(12.67f, 12.67f, 9.84f, 9.84f),
                                  L(3.33f, 12.67f, 6.16f, 9.84f), HI, PF(5, 5.6f, 5.6f, 3.6f, 3.6f, 8.0f, 1.7f, 12.4f, 3.6f, 10.4f, 5.6f),
                                  END };
