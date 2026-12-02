// The animation icons, in two tones (MR-A, extended to the animation review; included by icons_raster.c): the same style
// as icons_modeling.inc. The context (ruler, channel, curve's graph, the body) in the base layer, what the action acts
// on or makes (the key, the curve, the handles, the frames, the ghost) after HI in orange. Grid 16 x 16, y down.

// --- Transport (the timeline's buttons; the generic PLAY / REC... stay one-tone for the rest of the program) ----------
// The frame ruler at the bottom (base), the action above it (orange).
static const float I_AN_PLAY[] = { W(1.1f), L(1.0f, 14.6f, 15.0f, 14.6f), L(4.0f, 13.0f, 4.0f, 14.6f), L(8.0f, 13.0f, 8.0f, 14.6f),
                                   L(12.0f, 13.0f, 12.0f, 14.6f), HI, PF(3, 4.5f, 1.2f, 13.0f, 6.2f, 4.5f, 11.2f), END };
static const float I_AN_PAUSE[] = { W(1.1f), L(1.0f, 14.6f, 15.0f, 14.6f), L(4.0f, 13.0f, 4.0f, 14.6f), L(8.0f, 13.0f, 8.0f, 14.6f),
                                    L(12.0f, 13.0f, 12.0f, 14.6f), HI, RF(4.0f, 1.2f, 7.0f, 11.2f, 0.5f), RF(9.0f, 1.2f, 12.0f, 11.2f, 0.5f),
                                    END };
// First / last frame: the arrow runs to the bar at the range's end (orange).
static const float I_AN_JUMP_START[] = { W(1.1f), L(1.0f, 14.6f, 15.0f, 14.6f), PF(3, 6.0f, 6.0f, 13.5f, 1.6f, 13.5f, 10.4f), HI,
                                         RF(1.6f, 1.0f, 4.0f, 15.4f, 0.4f), END };
static const float I_AN_JUMP_END[] = { W(1.1f), L(1.0f, 14.6f, 15.0f, 14.6f), PF(3, 10.0f, 6.0f, 2.5f, 1.6f, 2.5f, 10.4f), HI,
                                       RF(12.0f, 1.0f, 14.4f, 15.4f, 0.4f), END };
// Previous / next key: the arrow goes to the key (orange diamond).
static const float I_AN_KEY_PREV[] = { W(1.1f), L(1.0f, 14.6f, 15.0f, 14.6f), PF(3, 8.0f, 6.5f, 14.4f, 2.6f, 14.4f, 10.4f), HI,
                                       PF(4, 4.0f, 2.4f, 7.6f, 6.5f, 4.0f, 10.6f, 0.4f, 6.5f), END };
static const float I_AN_KEY_NEXT[] = { W(1.1f), L(1.0f, 14.6f, 15.0f, 14.6f), PF(3, 8.0f, 6.5f, 1.6f, 2.6f, 1.6f, 10.4f), HI,
                                       PF(4, 12.0f, 2.4f, 15.6f, 6.5f, 12.0f, 10.6f, 8.4f, 6.5f), END };
// Auto key: a key (outline) recorded by itself (orange record dot).
static const float I_AN_AUTOKEY[] = { W(1.4f), PG(4, 6.0f, 2.0f, 11.0f, 7.5f, 6.0f, 13.0f, 1.0f, 7.5f), HI, D(11.6f, 11.6f, 3.4f), END };
// Preview range: the brackets of the range on the ruler (orange) and the loop.
static const float I_AN_PREVIEW_RANGE[] = { W(1.1f), L(1.0f, 14.6f, 15.0f, 14.6f), W(1.3f), AR(8.0f, 6.0f, 3.4f, 200, 480),
                                            PF(3, 4.3f, 9.6f, 5.0f, 6.4f, 7.4f, 8.6f), HI, W(1.9f), PL(3, 3.0f, 1.0f, 1.2f, 1.0f, 1.2f, 12.6f),
                                            PL(3, 13.0f, 1.0f, 14.8f, 1.0f, 14.8f, 12.6f), END };

// --- Keys ---------------------------------------------------------------------------------------------------------------
static const float I_AN_KEY_INSERT[] = { W(1.1f), A(0.55f), L(1.0f, 8.0f, 15.0f, 8.0f), A(1), W(1.4f), L(13.0f, 0.6f, 13.0f, 5.4f),
                                         L(10.6f, 3.0f, 15.4f, 3.0f), HI, PF(4, 7.0f, 2.6f, 12.4f, 8.0f, 7.0f, 13.4f, 1.6f, 8.0f), END };
static const float I_AN_KEY_DELETE[] = { W(1.1f), A(0.55f), L(1.0f, 8.0f, 15.0f, 8.0f), A(1), W(1.4f), L(10.6f, 3.0f, 15.4f, 3.0f), HI,
                                         W(1.7f), PG(4, 7.0f, 3.4f, 11.6f, 8.0f, 7.0f, 12.6f, 2.4f, 8.0f), END };
// Key types (the Dope Sheet's shapes): a channel (base line) and the key (orange).
static const float I_AN_KT_KEYFRAME[] = { W(1.4f), L(0.4f, 8.0f, 15.6f, 8.0f), HI,
                                          PF(4, 8.0f, 3.2f, 12.8f, 8.0f, 8.0f, 12.8f, 3.2f, 8.0f), END };
// Breakdown: a small key between two keys.
static const float I_AN_KT_BREAKDOWN[] = { W(1.1f), A(0.55f), L(0.6f, 8.0f, 15.4f, 8.0f), A(1), PG(4, 2.6f, 5.4f, 5.2f, 8.0f, 2.6f, 10.6f, 0.0f, 8.0f),
                                           PG(4, 13.4f, 5.4f, 16.0f, 8.0f, 13.4f, 10.6f, 10.8f, 8.0f), HI,
                                           PF(4, 8.0f, 5.4f, 10.6f, 8.0f, 8.0f, 10.6f, 5.4f, 8.0f), END };
// Moving hold: two keys joined by the hold bar.
static const float I_AN_KT_MOVING_HOLD[] = { W(1.2f), PG(4, 3.0f, 4.6f, 6.4f, 8.0f, 3.0f, 11.4f, -0.4f, 8.0f),
                                             PG(4, 13.0f, 4.6f, 16.4f, 8.0f, 13.0f, 11.4f, 9.6f, 8.0f), HI, RF(4.4f, 6.6f, 11.6f, 9.4f, 0.4f), END };
// Extreme: a big key with a ring (the extreme pose).
static const float I_AN_KT_EXTREME[] = { W(1.1f), A(0.55f), L(0.6f, 8.0f, 15.4f, 8.0f), A(1), W(1.3f),
                                         PG(4, 8.0f, 0.6f, 15.4f, 8.0f, 8.0f, 15.4f, 0.6f, 8.0f), HI,
                                         PF(4, 8.0f, 4.0f, 12.0f, 8.0f, 8.0f, 12.0f, 4.0f, 8.0f), END };
// Jitter: tiny keys close together.
static const float I_AN_KT_JITTER[] = { W(1.3f), L(0.6f, 13.0f, 15.4f, 13.0f), L(3.5f, 11.4f, 3.5f, 14.6f), L(8.0f, 11.4f, 8.0f, 14.6f),
                                        L(12.5f, 11.4f, 12.5f, 14.6f), HI,
                                        PF(4, 3.5f, 3.4f, 5.7f, 5.6f, 3.5f, 7.8f, 1.3f, 5.6f), PF(4, 8.0f, 4.6f, 10.2f, 6.8f, 8.0f, 9.0f, 5.8f, 6.8f),
                                        PF(4, 12.5f, 2.8f, 14.7f, 5.0f, 12.5f, 7.2f, 10.3f, 5.0f), END };
// Generated: a key outline made by a tool (the spark).
static const float I_AN_KT_GENERATED[] = { W(1.1f), A(0.55f), L(0.6f, 10.0f, 15.4f, 10.0f), A(1),
                                           PF(8, 12.8f, 0.2f, 13.6f, 2.2f, 15.6f, 3.0f, 13.6f, 3.8f, 12.8f, 5.8f, 12.0f, 3.8f, 10.0f, 3.0f, 12.0f, 2.2f),
                                           HI, W(1.9f), PG(4, 6.0f, 5.4f, 10.6f, 10.0f, 6.0f, 14.6f, 1.4f, 10.0f), END };

// --- Easing (where the motion is slow): a row of frames spaced like the motion (orange), ruler under it ---------------
static const float I_AN_EASE_IN[] = { W(1.0f), A(0.55f), L(1.0f, 12.0f, 15.0f, 12.0f), A(1), W(1.2f), L(10.0f, 14.6f, 14.0f, 14.6f),
                                      PF(3, 15.6f, 14.6f, 13.6f, 13.2f, 13.6f, 16.0f), HI, D(1.6f, 8.0f, 1.3f), D(3.4f, 8.0f, 1.3f),
                                      D(5.8f, 8.0f, 1.3f), D(9.2f, 8.0f, 1.3f), D(14.0f, 8.0f, 1.3f), END };
static const float I_AN_EASE_OUT[] = { W(1.0f), A(0.55f), L(1.0f, 12.0f, 15.0f, 12.0f), A(1), W(1.2f), L(2.0f, 14.6f, 6.0f, 14.6f),
                                       PF(3, 7.6f, 14.6f, 5.6f, 13.2f, 5.6f, 16.0f), HI, D(2.0f, 8.0f, 1.3f), D(6.8f, 8.0f, 1.3f),
                                       D(10.2f, 8.0f, 1.3f), D(12.6f, 8.0f, 1.3f), D(14.4f, 8.0f, 1.3f), END };
static const float I_AN_EASE_INOUT[] = { W(1.0f), A(0.55f), L(1.0f, 12.0f, 15.0f, 12.0f), A(1), HI, D(1.6f, 8.0f, 1.2f),
                                         D(3.2f, 8.0f, 1.2f), D(5.4f, 8.0f, 1.2f), D(8.0f, 8.0f, 1.2f), D(10.6f, 8.0f, 1.2f),
                                         D(12.8f, 8.0f, 1.2f), D(14.4f, 8.0f, 1.2f), END };
// Auto: the easing chosen by the curve's type (spark) over an even row.
static const float I_AN_EASE_AUTO[] = { W(1.0f), A(0.55f), L(1.0f, 13.0f, 15.0f, 13.0f), D(1.6f, 10.0f, 1.0f), D(5.0f, 10.0f, 1.0f),
                                        D(8.4f, 10.0f, 1.0f), D(11.8f, 10.0f, 1.0f), A(1), HI,
                                        PF(8, 8.0f, 0.4f, 9.2f, 3.4f, 12.2f, 4.6f, 9.2f, 5.8f, 8.0f, 8.8f, 6.8f, 5.8f, 3.8f, 4.6f, 6.8f, 3.4f), END };

// --- Handles: a key on the curve (base) and its handles (orange) -------------------------------------------------------
static const float I_AN_HD_AUTO_CLAMPED[] = { W(1.2f), AR(8.0f, 13.0f, 7.0f, 200, 340), D(8.0f, 6.0f, 1.5f), HI, W(1.6f),
                                              L(1.8f, 6.0f, 5.4f, 6.0f), L(10.6f, 6.0f, 14.2f, 6.0f), D(1.8f, 6.0f, 1.5f), D(14.2f, 6.0f, 1.5f), END };
static const float I_AN_HD_AUTO[] = { W(1.2f), PL(5, 1.0f, 14.0f, 4.0f, 11.0f, 8.0f, 8.0f, 12.0f, 4.0f, 15.0f, 1.0f), D(8.0f, 8.0f, 1.5f), HI,
                                      W(1.6f), L(2.6f, 12.0f, 5.8f, 9.8f), L(10.2f, 6.2f, 13.4f, 4.0f), D(2.6f, 12.0f, 1.5f), D(13.4f, 4.0f, 1.5f),
                                      END };
static const float I_AN_HD_VECTOR[] = { W(1.2f), PL(3, 1.0f, 13.0f, 8.0f, 3.0f, 15.0f, 13.0f), HI, W(1.6f), L(5.6f, 6.4f, 4.0f, 8.7f),
                                        L(10.4f, 6.4f, 12.0f, 8.7f), D(4.0f, 8.7f, 1.5f), D(12.0f, 8.7f, 1.5f),
                                        PF(4, 8.0f, 0.8f, 10.2f, 3.0f, 8.0f, 5.2f, 5.8f, 3.0f), END };
static const float I_AN_HD_ALIGNED[] = { W(1.2f), AR(8.0f, 15.0f, 8.0f, 205, 335), D(8.0f, 7.0f, 1.5f), HI, W(1.6f), L(0.8f, 9.4f, 5.6f, 7.8f),
                                         L(10.4f, 6.2f, 12.6f, 5.5f), D(0.8f, 9.4f, 1.5f), D(12.6f, 5.5f, 1.5f), END };
static const float I_AN_HD_FREE[] = { W(1.2f), AR(8.0f, 15.0f, 8.0f, 205, 335), D(8.0f, 7.0f, 1.5f), HI, W(1.6f), L(5.8f, 5.2f, 3.4f, 1.8f),
                                      L(10.4f, 8.0f, 13.6f, 10.6f), D(3.4f, 1.8f, 1.5f), D(13.6f, 10.6f, 1.5f), END };
// Plateau: flat across the hold between two keys of the same value.
static const float I_AN_HD_PLATEAU[] = { W(1.2f), PL(2, 0.8f, 14.0f, 3.0f, 6.0f), PL(2, 13.0f, 6.0f, 15.2f, 14.0f), D(3.0f, 6.0f, 1.4f),
                                         D(13.0f, 6.0f, 1.4f), HI, W(2.0f), L(4.8f, 6.0f, 11.2f, 6.0f), END };

// --- Extrapolation: the keyed part (base, its keys) and the curve before and after (orange) ----------------------------
static const float I_AN_EX_CONSTANT[] = { W(1.3f), L(5.0f, 11.0f, 11.0f, 5.0f), D(5.0f, 11.0f, 1.3f), D(11.0f, 5.0f, 1.3f), HI, W(1.9f),
                                          L(0.4f, 11.0f, 3.0f, 11.0f), L(13.0f, 5.0f, 15.6f, 5.0f), END };
static const float I_AN_EX_LINEAR[] = { W(1.3f), L(5.0f, 11.0f, 11.0f, 5.0f), D(5.0f, 11.0f, 1.3f), D(11.0f, 5.0f, 1.3f), HI, W(1.9f),
                                        L(0.6f, 15.4f, 3.4f, 12.6f), L(12.6f, 3.4f, 15.4f, 0.6f), END };
static const float I_AN_EX_CYCLE[] = { W(1.3f), AR(8.0f, 10.0f, 2.3f, 180, 360), HI, W(1.7f), AR(3.0f, 10.0f, 2.3f, 180, 360),
                                       AR(13.0f, 10.0f, 2.3f, 180, 360), LO, W(1.0f), A(0.55f), L(5.5f, 13.6f, 10.5f, 13.6f), L(5.5f, 12.6f, 5.5f, 14.6f),
                                       L(10.5f, 12.6f, 10.5f, 14.6f), END };
static const float I_AN_EX_CYCLE_OFFSET[] = { W(1.3f), AR(8.0f, 9.0f, 2.6f, 180, 360), D(5.4f, 9.0f, 1.2f), D(10.6f, 9.0f, 1.2f), HI, W(1.7f),
                                              AR(2.4f, 13.4f, 2.6f, 230, 360), AR(13.6f, 4.6f, 2.6f, 180, 310), END };
static const float I_AN_EX_PINGPONG[] = { W(1.3f), L(5.4f, 12.0f, 10.6f, 4.0f), D(5.4f, 12.0f, 1.2f), D(10.6f, 4.0f, 1.2f), HI, W(1.7f),
                                          L(3.4f, 9.0f, 0.6f, 4.6f), L(12.6f, 7.0f, 15.4f, 11.4f), END };

// --- The Animation Timeline's tools ------------------------------------------------------------------------------------
// Nudge: the key (orange) pushed along the channel.
static const float I_ATL_NUDGE_L[] = { W(1.1f), A(0.55f), L(0.6f, 8.0f, 15.4f, 8.0f), A(1), W(1.4f), L(6.0f, 13.0f, 3.4f, 13.0f),
                                       PF(3, 0.8f, 13.0f, 3.4f, 11.2f, 3.4f, 14.8f), HI, PF(4, 10.0f, 3.4f, 14.6f, 8.0f, 10.0f, 12.6f, 5.4f, 8.0f),
                                       END };
static const float I_ATL_NUDGE_R[] = { W(1.1f), A(0.55f), L(0.6f, 8.0f, 15.4f, 8.0f), A(1), W(1.4f), L(10.0f, 13.0f, 12.6f, 13.0f),
                                       PF(3, 15.2f, 13.0f, 12.6f, 11.2f, 12.6f, 14.8f), HI, PF(4, 6.0f, 3.4f, 10.6f, 8.0f, 6.0f, 12.6f, 1.4f, 8.0f),
                                       END };
// Smart key: a key (orange) put on the curve without changing its shape.
static const float I_ATL_SMART_KEY[] = { W(1.3f), PL(7, 0.6f, 13.0f, 3.0f, 11.6f, 5.4f, 9.2f, 8.0f, 7.4f, 10.6f, 6.2f, 13.0f, 5.0f, 15.4f, 3.0f),
                                         HI, PF(4, 8.0f, 4.0f, 11.4f, 7.4f, 8.0f, 10.8f, 4.6f, 7.4f), END };
// Insert / remove inbetweens: the frames between two keys (orange) opened or closed.
static const float I_ATL_INB_ADD[] = { W(1.3f), PF(4, 2.4f, 5.4f, 4.6f, 7.6f, 2.4f, 9.8f, 0.2f, 7.6f), PF(4, 13.6f, 5.4f, 15.8f, 7.6f, 13.6f, 9.8f, 11.4f, 7.6f),
                                       L(1.0f, 13.6f, 3.6f, 13.6f), PF(3, 0.0f, 13.6f, 1.8f, 12.2f, 1.8f, 15.0f), L(12.4f, 13.6f, 15.0f, 13.6f),
                                       PF(3, 16.0f, 13.6f, 14.2f, 12.2f, 14.2f, 15.0f), HI, RF(6.0f, 3.4f, 10.0f, 11.8f, 0.4f), END };
static const float I_ATL_INB_REMOVE[] = { W(1.3f), PF(4, 2.4f, 5.4f, 4.6f, 7.6f, 2.4f, 9.8f, 0.2f, 7.6f), PF(4, 13.6f, 5.4f, 15.8f, 7.6f, 13.6f, 9.8f, 11.4f, 7.6f),
                                          L(0.4f, 13.6f, 3.0f, 13.6f), PF(3, 4.8f, 13.6f, 3.0f, 12.2f, 3.0f, 15.0f), L(13.0f, 13.6f, 15.6f, 13.6f),
                                          PF(3, 11.2f, 13.6f, 13.0f, 12.2f, 13.0f, 15.0f), HI, W(1.8f), PG(4, 6.6f, 4.0f, 9.4f, 4.0f, 9.4f, 11.2f, 6.6f, 11.2f),
                                          L(6.6f, 11.2f, 9.4f, 4.0f), END };
// Reduce: many keys (faded) on the curve, few left (orange).
static const float I_ATL_REDUCE[] = { W(1.2f), PL(5, 0.8f, 12.5f, 4.4f, 6.0f, 8.0f, 4.0f, 11.6f, 6.0f, 15.2f, 12.5f), A(0.6f), D(2.6f, 9.2f, 0.9f),
                                      D(6.2f, 4.9f, 0.9f), D(9.8f, 4.9f, 0.9f), D(13.4f, 9.2f, 0.9f), A(1), HI, D(0.8f, 12.5f, 1.6f),
                                      D(8.0f, 4.0f, 1.6f), D(15.2f, 12.5f, 1.6f), END };
// Steps: keys every N frames (orange) on the ruler.
static const float I_ATL_STEPS[] = { W(1.1f), L(0.6f, 13.4f, 15.4f, 13.4f), L(1.6f, 11.6f, 1.6f, 15.2f), L(5.8f, 12.2f, 5.8f, 14.6f),
                                     L(10.2f, 12.2f, 10.2f, 14.6f), L(14.4f, 11.6f, 14.4f, 15.2f), HI,
                                     PF(4, 1.6f, 3.6f, 3.8f, 5.8f, 1.6f, 8.0f, -0.6f, 5.8f), PF(4, 5.8f, 3.6f, 8.0f, 5.8f, 5.8f, 8.0f, 3.6f, 5.8f),
                                     PF(4, 10.2f, 3.6f, 12.4f, 5.8f, 10.2f, 8.0f, 8.0f, 5.8f), PF(4, 14.4f, 3.6f, 16.6f, 5.8f, 14.4f, 8.0f, 12.2f, 5.8f),
                                     END };
// Euler filter: a rotation curve with a 360° jump (faded) made continuous (orange).
static const float I_ATL_EULER[] = { W(1.1f), A(0.5f), PL(2, 0.8f, 12.0f, 7.6f, 2.0f), L(8.4f, 14.0f, 15.2f, 4.0f), A(1), HI, W(1.9f),
                                     PL(3, 0.8f, 12.0f, 8.0f, 7.8f, 15.2f, 3.6f), END };
// Retime: the range of the selected keys (orange bracket) stretched.
static const float I_ATL_RETIME[] = { W(1.3f), L(2.6f, 12.6f, 0.4f, 12.6f), PF(3, -0.6f, 12.6f, 1.6f, 11.0f, 1.6f, 14.2f),
                                      L(13.4f, 12.6f, 15.6f, 12.6f), PF(3, 16.6f, 12.6f, 14.4f, 11.0f, 14.4f, 14.2f), HI,
                                      PF(4, 4.0f, 3.0f, 6.4f, 5.4f, 4.0f, 7.8f, 1.6f, 5.4f), PF(4, 12.0f, 3.0f, 14.4f, 5.4f, 12.0f, 7.8f, 9.6f, 5.4f),
                                      W(1.6f), L(4.0f, 9.6f, 12.0f, 9.6f), END };
// Stagger: the same key on each row, a step later every row (orange staircase).
static const float I_ATL_STAGGER[] = { W(1.0f), A(0.5f), L(0.6f, 3.0f, 15.4f, 3.0f), L(0.6f, 8.0f, 15.4f, 8.0f), L(0.6f, 13.0f, 15.4f, 13.0f),
                                       A(1), HI, PF(4, 3.0f, 0.6f, 5.4f, 3.0f, 3.0f, 5.4f, 0.6f, 3.0f), PF(4, 8.0f, 5.6f, 10.4f, 8.0f, 8.0f, 10.4f, 5.6f, 8.0f),
                                       PF(4, 13.0f, 10.6f, 15.4f, 13.0f, 13.0f, 15.4f, 10.6f, 13.0f), END };
// Overlap: a curve (base) and the same curve a little later (orange).
static const float I_ATL_OVERLAP[] = { W(1.3f), AR(4.6f, 10.0f, 3.8f, 180, 360), AR(12.2f, 10.0f, 3.8f, 0, 90), HI, W(1.8f),
                                       AR(7.8f, 7.0f, 3.8f, 180, 360), AR(15.4f, 7.0f, 3.8f, 0, 50), END };
// Tween machine family (sliders): tween = a key placed between its neighbors; blend to neighbor, push, ease, time offset.
static const float I_AN_TWEEN[] = { W(1.2f), PG(4, 2.4f, 9.8f, 4.6f, 12.0f, 2.4f, 14.2f, 0.2f, 12.0f), PG(4, 13.6f, 1.8f, 15.8f, 4.0f, 13.6f, 6.2f, 11.4f, 4.0f),
                                    A(0.5f), W(1.0f), L(4.4f, 10.6f, 11.6f, 5.4f), A(1), HI, PF(4, 8.0f, 4.8f, 11.2f, 8.0f, 8.0f, 11.2f, 4.8f, 8.0f), END };
static const float I_AN_BLEND_NEIGHBOR[] = { W(1.2f), PG(4, 13.6f, 5.8f, 15.8f, 8.0f, 13.6f, 10.2f, 11.4f, 8.0f), W(1.3f), L(6.6f, 8.0f, 8.8f, 8.0f),
                                             PF(3, 11.0f, 8.0f, 8.8f, 6.4f, 8.8f, 9.6f), HI, PF(4, 3.4f, 4.6f, 6.8f, 8.0f, 3.4f, 11.4f, 0.0f, 8.0f), END };
static const float I_AN_PUSH_POSE[] = { W(1.2f), A(0.5f), PG(4, 6.0f, 5.6f, 8.4f, 8.0f, 6.0f, 10.4f, 3.6f, 8.0f), A(1), W(1.3f),
                                        L(1.0f, 14.4f, 6.0f, 14.4f), L(10.0f, 14.4f, 15.0f, 14.4f), PF(3, 16.0f, 14.4f, 13.8f, 12.8f, 13.8f, 16.0f), HI,
                                        PF(4, 11.4f, 3.4f, 16.0f, 8.0f, 11.4f, 12.6f, 6.8f, 8.0f), END };
static const float I_AN_EASE_SLIDER[] = { W(1.0f), A(0.5f), L(1.0f, 14.0f, 15.0f, 14.0f), A(1), W(1.2f), PG(4, 2.0f, 9.6f, 3.6f, 11.2f, 2.0f, 12.8f, 0.4f, 11.2f),
                                          PG(4, 14.0f, 1.6f, 15.6f, 3.2f, 14.0f, 4.8f, 12.4f, 3.2f), HI, W(1.8f), AR(14.0f, 11.2f, 10.6f, 180, 260), END };
static const float I_AN_TIME_OFFSET[] = { W(1.3f), AR(8.0f, 8.0f, 6.0f, 280, 600), L(8.0f, 8.0f, 8.0f, 4.4f), HI, W(1.9f), L(8.0f, 8.0f, 11.2f, 9.8f),
                                          D(8.0f, 8.0f, 1.4f), END };

// --- Pose, mirroring, locators, markers ----------------------------------------------------------------------------------
// A small posed figure: head, spine, arms, legs (base or orange).
static const float I_AN_POSE_COPY[] = { W(1.2f), R(0.8f, 4.6f, 9.0f, 15.2f, 1.0f), HI, W(1.5f), C(11.2f, 2.6f, 1.6f), L(11.2f, 4.4f, 11.2f, 8.8f),
                                        L(8.4f, 5.6f, 14.4f, 5.4f), L(11.2f, 8.8f, 9.2f, 12.4f), L(11.2f, 8.8f, 13.4f, 12.0f), END };
static const float I_POSE_PASTE[] = { W(1.3f), R(2.0f, 2.6f, 14.0f, 15.0f, 1.2f), RF(5.5f, 1.0f, 10.5f, 4.0f, 0.6f), HI, W(1.5f), C(8.0f, 6.4f, 1.4f),
                                      L(8.0f, 8.0f, 8.0f, 11.2f), L(5.4f, 9.0f, 10.6f, 9.0f), L(8.0f, 11.2f, 6.2f, 13.6f), L(8.0f, 11.2f, 9.8f, 13.6f), END };
static const float I_POSE_PASTE_MIRROR[] = { W(1.3f), R(1.0f, 2.6f, 15.0f, 15.0f, 1.2f), RF(5.5f, 1.0f, 10.5f, 4.0f, 0.6f), W(1.0f), A(0.6f),
                                             L(8.0f, 5.0f, 8.0f, 14.0f), A(1), HI, W(1.4f), C(4.6f, 6.6f, 1.2f), L(4.6f, 8.0f, 4.6f, 13.6f),
                                             L(2.8f, 9.6f, 6.4f, 8.6f), C(11.4f, 6.6f, 1.2f), L(11.4f, 8.0f, 11.4f, 13.6f), L(13.2f, 9.6f, 9.6f, 8.6f), END };
// Mirror animation: a curve and its mirrored copy (orange) across the axis.
static const float I_AN_MIRROR_ANIM[] = { W(1.3f), PL(4, 0.8f, 13.0f, 3.0f, 6.0f, 5.4f, 9.0f, 7.0f, 3.0f), W(1.0f), A(0.6f), L(8.0f, 0.6f, 8.0f, 2.6f),
                                          L(8.0f, 4.6f, 8.0f, 6.6f), L(8.0f, 8.6f, 8.0f, 10.6f), L(8.0f, 12.6f, 8.0f, 14.6f), A(1), HI, W(1.8f),
                                          PL(4, 15.2f, 13.0f, 13.0f, 6.0f, 10.6f, 9.0f, 9.0f, 3.0f), END };
// Temporary pivot: the rotation around a point put on the selection (orange).
static const float I_AN_TEMP_PIVOT[] = { W(1.3f), AR(8.0f, 8.0f, 6.0f, 300, 590), PF(3, 7.2f, 1.9f, 6.2f, 5.1f, 3.6f, 1.6f), HI, W(1.4f),
                                         C(8.0f, 8.0f, 2.4f), L(8.0f, 4.6f, 8.0f, 5.2f), L(8.0f, 10.8f, 8.0f, 11.4f), L(4.6f, 8.0f, 5.2f, 8.0f),
                                         L(10.8f, 8.0f, 11.4f, 8.0f), END };
// Locator: a world-space locator (orange cross) followed by the bone.
static const float I_AN_LOCATOR[] = { W(1.3f), PF(4, 1.0f, 15.0f, 2.2f, 10.8f, 7.4f, 7.4f, 4.6f, 13.6f), D(1.0f, 15.0f, 1.4f), A(0.6f), W(1.0f),
                                      L(6.4f, 9.6f, 8.6f, 7.6f), A(1), HI, W(1.7f), L(11.4f, 1.0f, 11.4f, 9.4f), L(7.2f, 5.2f, 15.6f, 5.2f),
                                      L(8.6f, 2.4f, 14.2f, 8.0f), END };
// Aim locator: the bone points at a target (orange).
static const float I_AN_AIM_LOCATOR[] = { W(1.3f), PF(4, 1.0f, 15.0f, 2.2f, 10.8f, 7.4f, 7.4f, 4.6f, 13.6f), D(1.0f, 15.0f, 1.4f), A(0.6f),
                                          W(1.0f), L(7.0f, 9.0f, 10.0f, 6.0f), A(1), HI, W(1.4f), C(12.4f, 3.6f, 3.0f), D(12.4f, 3.6f, 1.1f), END };
// Bake back: the motion of the locator (faded path) written into keys (orange) on the target.
static const float I_LOC_BAKE[] = { W(1.1f), A(0.55f), AR(8.0f, 16.0f, 10.0f, 230, 310), A(1), W(1.3f), L(8.0f, 0.6f, 8.0f, 2.8f),
                                    PF(3, 8.0f, 5.4f, 5.8f, 2.6f, 10.2f, 2.6f), HI, PF(4, 3.0f, 8.6f, 5.0f, 10.6f, 3.0f, 12.6f, 1.0f, 10.6f),
                                    PF(4, 8.0f, 6.0f, 10.0f, 8.0f, 8.0f, 10.0f, 6.0f, 8.0f), PF(4, 13.0f, 8.6f, 15.0f, 10.6f, 13.0f, 12.6f, 11.0f, 10.6f),
                                    END };
// Markers: the flag on the ruler (for everyone / only the active character, its head).
static const float I_MARKER[] = { W(1.3f), L(4.5f, 1.0f, 4.5f, 15.0f), L(1.0f, 15.0f, 15.0f, 15.0f), HI,
                                  PF(5, 5.6f, 1.5f, 14.4f, 1.5f, 12.0f, 4.9f, 14.4f, 8.3f, 5.6f, 8.3f), END };
static const float I_MARKER_CHAR[] = { W(1.3f), L(2.4f, 1.0f, 2.4f, 15.0f), L(1.0f, 15.0f, 15.0f, 15.0f), C(11.0f, 6.4f, 2.0f),
                                       L(11.0f, 8.6f, 11.0f, 12.6f), HI, PF(5, 3.4f, 1.5f, 9.4f, 1.5f, 7.8f, 3.6f, 9.4f, 5.8f, 3.4f, 5.8f), END };
static const float I_AN_MARKER_FILTER[] = { W(1.2f), PG(4, 0.8f, 1.6f, 10.4f, 1.6f, 6.8f, 6.6f, 6.8f, 11.0f), HI,
                                            PF(5, 9.0f, 8.0f, 15.2f, 8.0f, 13.6f, 10.2f, 15.2f, 12.4f, 9.0f, 12.4f), W(1.4f), L(9.0f, 7.4f, 9.0f, 15.4f),
                                            END };

// --- Viewing the motion -------------------------------------------------------------------------------------------------
// Onion skin: the pose now (base) and its ghosts before and after (orange, faded).
static const float I_ONION[] = { W(1.6f), C(8.0f, 4.0f, 2.0f), L(8.0f, 6.4f, 8.0f, 10.6f), L(8.0f, 10.6f, 6.2f, 15.0f), L(8.0f, 10.6f, 9.8f, 15.0f),
                                 HI, A(0.85f), W(1.2f), C(2.6f, 5.0f, 1.5f), L(2.6f, 6.8f, 2.6f, 14.6f), C(13.4f, 5.0f, 1.5f),
                                 L(13.4f, 6.8f, 13.4f, 14.6f), END };
// Motion path: the dotted path (orange) to the moving point.
static const float I_MOTION_PATH[] = { W(1.3f), C(13.0f, 3.2f, 2.2f), HI, D(1.6f, 14.2f, 1.1f), D(3.4f, 11.4f, 1.1f), D(5.4f, 9.0f, 1.1f),
                                       D(7.6f, 7.0f, 1.1f), D(9.8f, 5.4f, 1.1f), END };
// Playblast: the view recorded as a movie (orange play inside the frame).
static const float I_PLAYBLAST[] = { W(1.3f), R(1.0f, 3.0f, 15.0f, 13.0f, 1.2f), L(1.0f, 5.6f, 15.0f, 5.6f), L(1.0f, 10.4f, 15.0f, 10.4f), HI,
                                     PF(3, 6.4f, 6.4f, 10.4f, 8.0f, 6.4f, 9.6f), END };

// --- Animation editors ----------------------------------------------------------------------------------------------------
static const float I_EDITOR_TIMELINE[] = { W(1.1f), L(0.6f, 13.0f, 15.4f, 13.0f), L(2.0f, 11.4f, 2.0f, 14.6f), L(6.0f, 12.0f, 6.0f, 14.0f),
                                           L(10.0f, 12.0f, 10.0f, 14.0f), L(14.0f, 11.4f, 14.0f, 14.6f), HI, RF(7.0f, 1.0f, 11.0f, 4.0f, 0.6f),
                                           W(1.6f), L(9.0f, 4.0f, 9.0f, 10.6f), END };
static const float I_EDITOR_DOPESHEET[] = { W(1.0f), A(0.55f), L(0.6f, 3.0f, 15.4f, 3.0f), L(0.6f, 8.0f, 15.4f, 8.0f), L(0.6f, 13.0f, 15.4f, 13.0f),
                                            A(1), W(1.2f), PG(4, 11.0f, 5.8f, 13.2f, 8.0f, 11.0f, 10.2f, 8.8f, 8.0f), HI,
                                            PF(4, 4.0f, 0.8f, 6.2f, 3.0f, 4.0f, 5.2f, 1.8f, 3.0f), PF(4, 4.0f, 5.8f, 6.2f, 8.0f, 4.0f, 10.2f, 1.8f, 8.0f),
                                            PF(4, 11.0f, 10.8f, 13.2f, 13.0f, 11.0f, 15.2f, 8.8f, 13.0f), END };
static const float I_EDITOR_GRAPH[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.2f), L(0.8f, 15.2f, 15.2f, 15.2f), A(1), HI, W(1.8f),
                                        PL(9, 2.0f, 12.6f, 3.6f, 10.0f, 5.2f, 6.6f, 6.8f, 4.6f, 8.4f, 5.6f, 10.0f, 8.6f, 11.6f, 11.0f, 13.2f, 11.4f,
                                           15.0f, 9.8f),
                                        END };
static const float I_EDITOR_NLA[] = { W(1.3f), R(0.8f, 1.8f, 9.0f, 6.2f, 0.8f), R(4.0f, 9.8f, 15.2f, 14.2f, 0.8f), HI,
                                      RF(10.4f, 1.8f, 15.2f, 6.2f, 0.8f), END };
static const float I_EDITOR_ANIMGRAPH[] = { W(1.3f), R(0.8f, 1.0f, 6.4f, 5.6f, 1.0f), R(0.8f, 10.4f, 6.4f, 15.0f, 1.0f), L(6.4f, 3.3f, 9.0f, 6.4f),
                                            L(6.4f, 12.7f, 9.0f, 9.6f), HI, RF(9.6f, 5.6f, 15.2f, 10.4f, 1.0f), END };
static const float I_ANIM_LAYERS[] = { W(1.3f), PG(4, 8.0f, 8.2f, 15.0f, 11.2f, 8.0f, 14.2f, 1.0f, 11.2f), A(0.75f),
                                       PG(4, 8.0f, 5.2f, 15.0f, 8.2f, 8.0f, 11.2f, 1.0f, 8.2f), A(1), HI,
                                       PF(4, 8.0f, 1.0f, 14.2f, 3.8f, 8.0f, 6.6f, 1.8f, 3.8f), END };
// Animation Timeline (the animator's editor): the ruler, keys (orange) and the playhead.
static const float I_ANIM_TIMELINE[] = { W(1.1f), L(0.6f, 14.0f, 15.4f, 14.0f), W(1.4f), L(10.0f, 1.0f, 10.0f, 15.0f), HI,
                                         PF(4, 3.4f, 4.4f, 5.6f, 6.6f, 3.4f, 8.8f, 1.2f, 6.6f), PF(4, 13.4f, 7.4f, 15.6f, 9.6f, 13.4f, 11.8f, 11.2f, 9.6f),
                                         END };
// Character picker: the body's buttons, one picked (orange).
static const float I_PICKER[] = { W(1.2f), C(8.0f, 3.0f, 2.0f), R(5.6f, 6.0f, 10.4f, 10.4f, 0.6f), R(1.0f, 6.0f, 4.4f, 9.0f, 0.6f),
                                  R(5.6f, 11.6f, 7.6f, 15.2f, 0.5f), R(8.4f, 11.6f, 10.4f, 15.2f, 0.5f), HI, RF(11.6f, 6.0f, 15.0f, 9.0f, 0.6f), END };
// Pose library: the poses as cards, one figure orange.
static const float I_AN_POSE_LIB[] = { W(1.2f), R(0.8f, 0.8f, 7.0f, 7.0f, 0.8f), R(9.0f, 9.0f, 15.2f, 15.2f, 0.8f), R(0.8f, 9.0f, 7.0f, 15.2f, 0.8f),
                                       HI, W(1.4f), C(12.1f, 2.4f, 1.1f), L(12.1f, 3.6f, 12.1f, 5.6f), L(10.0f, 4.4f, 14.2f, 4.2f),
                                       L(12.1f, 5.6f, 10.8f, 7.4f), L(12.1f, 5.6f, 13.4f, 7.4f), END };
// Apply the pose mirrored: a figure and its mirror (orange) across the axis.
static const float I_AN_POSE_MIRROR[] = { W(1.4f), C(4.0f, 3.4f, 1.6f), L(4.0f, 5.2f, 4.0f, 10.0f), L(1.4f, 7.6f, 6.6f, 6.0f), L(4.0f, 10.0f, 2.2f, 14.6f),
                                          L(4.0f, 10.0f, 5.8f, 14.6f), W(1.0f), A(0.6f), L(8.0f, 1.0f, 8.0f, 3.0f), L(8.0f, 5.0f, 8.0f, 7.0f),
                                          L(8.0f, 9.0f, 8.0f, 11.0f), L(8.0f, 13.0f, 8.0f, 15.0f), A(1), HI, W(1.4f), C(12.0f, 3.4f, 1.6f),
                                          L(12.0f, 5.2f, 12.0f, 10.0f), L(14.6f, 7.6f, 9.4f, 6.0f), L(12.0f, 10.0f, 13.8f, 14.6f), L(12.0f, 10.0f, 10.2f, 14.6f),
                                          END };
// Channel sets: rows of channels, a set of them (orange bracket and rows).
static const float I_AN_CHANNEL_SET[] = { W(1.2f), L(5.0f, 2.0f, 15.0f, 2.0f), L(5.0f, 14.0f, 15.0f, 14.0f), HI, W(1.7f), L(5.0f, 6.0f, 15.0f, 6.0f),
                                          L(5.0f, 10.0f, 15.0f, 10.0f), PL(4, 3.2f, 4.4f, 1.0f, 4.4f, 1.0f, 11.6f, 3.2f, 11.6f), END };

// --- Reserved for the animation subchats (AN-B, AN-C, AN-D) --------------------------------------------------------------
// Space switch: a control (orange) moved from one space to another without a jump.
static const float I_AN_SPACE_SWITCH[] = { W(1.2f), R(0.6f, 4.0f, 6.0f, 9.4f, 0.4f), R(10.0f, 4.0f, 15.4f, 9.4f, 0.4f), W(1.3f),
                                           AR(8.0f, 6.0f, 5.6f, 210, 330), PF(3, 13.6f, 2.6f, 12.8f, 0.0f, 11.0f, 1.4f), HI, D(12.7f, 6.7f, 1.6f),
                                           W(1.6f), L(1.0f, 13.4f, 15.0f, 13.4f), END };
// Temporary space: a control (orange) inside a dashed, temporary frame.
static const float I_AN_TEMP_SPACE[] = { W(1.2f), L(1.0f, 1.0f, 4.0f, 1.0f), L(7.0f, 1.0f, 9.0f, 1.0f), L(12.0f, 1.0f, 15.0f, 1.0f),
                                         L(1.0f, 15.0f, 4.0f, 15.0f), L(7.0f, 15.0f, 9.0f, 15.0f), L(12.0f, 15.0f, 15.0f, 15.0f),
                                         L(1.0f, 1.0f, 1.0f, 4.0f), L(1.0f, 7.0f, 1.0f, 9.0f), L(1.0f, 12.0f, 1.0f, 15.0f), L(15.0f, 1.0f, 15.0f, 4.0f),
                                         L(15.0f, 7.0f, 15.0f, 9.0f), L(15.0f, 12.0f, 15.0f, 15.0f), HI, W(1.6f), C(8.0f, 8.0f, 3.0f), D(8.0f, 8.0f, 1.0f),
                                         END };
// Copy / paste world transform: the world (globe) and the transform (orange axes) taken out or put back.
static const float I_AN_COPY_WORLD[] = { W(1.1f), C(5.0f, 10.6f, 4.4f), E(5.0f, 10.6f, 1.8f, 4.4f), L(0.6f, 10.6f, 9.4f, 10.6f), W(1.3f),
                                         L(8.4f, 7.2f, 10.0f, 5.6f), HI, W(1.6f), L(12.2f, 0.8f, 12.2f, 5.4f), L(12.2f, 5.4f, 15.6f, 5.4f),
                                         L(12.2f, 5.4f, 9.6f, 8.0f), D(12.2f, 5.4f, 1.1f), END };
static const float I_AN_PASTE_WORLD[] = { W(1.1f), C(10.6f, 10.6f, 4.4f), E(10.6f, 10.6f, 1.8f, 4.4f), L(6.2f, 10.6f, 15.0f, 10.6f), HI, W(1.6f),
                                          L(3.6f, 0.8f, 3.6f, 5.4f), L(3.6f, 5.4f, 7.0f, 5.4f), L(3.6f, 5.4f, 1.0f, 8.0f), D(3.6f, 5.4f, 1.1f), LO,
                                          W(1.3f), L(6.4f, 7.6f, 7.6f, 8.8f), END };
// Sticky: a foot (orange) pinned to the ground, the lock above.
static const float I_AN_STICKY[] = { W(1.3f), L(0.6f, 14.6f, 15.4f, 14.6f), R(10.2f, 3.6f, 15.0f, 7.8f, 0.6f), AR(12.6f, 3.6f, 1.8f, 180, 360), HI,
                                     PF(6, 2.0f, 4.0f, 5.0f, 4.0f, 5.4f, 9.6f, 9.6f, 10.6f, 9.6f, 13.0f, 2.0f, 13.0f), END };
// Keying group: properties keyed together (orange keys on every row, the bracket).
static const float I_AN_KEYING_GROUP[] = { W(1.0f), A(0.5f), L(0.6f, 3.0f, 15.4f, 3.0f), L(0.6f, 8.0f, 15.4f, 8.0f), L(0.6f, 13.0f, 15.4f, 13.0f),
                                           A(1), W(1.3f), PL(4, 6.2f, 0.6f, 4.6f, 0.6f, 4.6f, 15.4f, 6.2f, 15.4f), PL(4, 9.8f, 0.6f, 11.4f, 0.6f, 11.4f, 15.4f, 9.8f, 15.4f),
                                           HI, PF(4, 8.0f, 0.8f, 10.2f, 3.0f, 8.0f, 5.2f, 5.8f, 3.0f), PF(4, 8.0f, 5.8f, 10.2f, 8.0f, 8.0f, 10.2f, 5.8f, 8.0f),
                                           PF(4, 8.0f, 10.8f, 10.2f, 13.0f, 8.0f, 15.2f, 5.8f, 13.0f), END };
// Smart bake: keys (orange) only where the source had keys, on the baked curve.
static const float I_AN_SMART_BAKE[] = { W(1.2f), PL(5, 0.8f, 12.0f, 4.4f, 5.0f, 8.0f, 9.0f, 11.6f, 4.0f, 15.2f, 10.0f), A(0.5f), W(1.0f),
                                         L(4.4f, 7.0f, 4.4f, 15.2f), L(11.6f, 6.0f, 11.6f, 15.2f), L(0.6f, 15.2f, 15.4f, 15.2f), A(1), HI,
                                         PF(4, 4.4f, 2.6f, 6.8f, 5.0f, 4.4f, 7.4f, 2.0f, 5.0f), PF(4, 11.6f, 1.6f, 14.0f, 4.0f, 11.6f, 6.4f, 9.2f, 4.0f), END };
// Draw-over: a pencil (base) and the stroke (orange) drawn on the frame.
static const float I_AN_DRAWOVER[] = { W(1.1f), A(0.55f), R(0.6f, 0.6f, 15.4f, 12.0f, 1.0f), A(1), W(1.8f), L(9.6f, 15.4f, 15.4f, 9.6f),
                                       PF(3, 8.2f, 16.0f, 9.0f, 13.4f, 10.9f, 15.3f), HI, W(1.7f),
                                       PL(5, 2.4f, 9.0f, 4.4f, 4.0f, 6.6f, 7.4f, 9.0f, 3.0f, 12.6f, 6.4f), END };
// Ghost: a ghost sheet (orange) over the pose it repeats.
static const float I_AN_GHOST[] = { W(1.2f), A(0.6f), C(11.6f, 4.0f, 1.6f), L(11.6f, 5.8f, 11.6f, 10.6f), L(11.6f, 10.6f, 10.2f, 14.8f),
                                    L(11.6f, 10.6f, 13.0f, 14.8f), A(1), HI,
                                    PF(9, 1.0f, 15.0f, 1.0f, 6.0f, 2.2f, 2.4f, 5.0f, 1.0f, 7.8f, 2.4f, 9.0f, 6.0f, 9.0f, 15.0f, 6.4f, 13.2f, 3.6f, 15.0f),
                                    ER, D(3.6f, 6.0f, 0.9f), D(6.4f, 6.0f, 0.9f), END };
// Arc tracker: the arc a body part draws, its frames marked (orange ticks).
static const float I_AN_ARC[] = { W(1.3f), AR(8.0f, 15.0f, 7.2f, 190, 350), HI, W(1.6f), L(0.6f, 11.2f, 2.4f, 12.0f), L(4.2f, 6.0f, 5.4f, 7.6f),
                                  L(8.0f, 4.8f, 8.0f, 6.6f), L(11.8f, 6.0f, 10.6f, 7.6f), L(15.4f, 11.2f, 13.6f, 12.0f), END };
// Spacing chart: the path (base) and where each frame falls on it (orange ticks, close at the ends).
static const float I_AN_SPACING[] = { W(1.3f), L(0.6f, 14.4f, 15.4f, 14.4f), L(0.6f, 12.8f, 0.6f, 15.6f), L(15.4f, 12.8f, 15.4f, 15.6f),
                                      HI, W(1.6f), L(1.4f, 2.0f, 1.4f, 10.0f), L(2.8f, 3.0f, 2.8f, 9.0f), L(5.2f, 3.0f, 5.2f, 9.0f),
                                      L(8.8f, 3.0f, 8.8f, 9.0f), L(12.2f, 3.0f, 12.2f, 9.0f), L(14.6f, 2.0f, 14.6f, 10.0f), END };
// Center of mass: the CoM symbol (orange quarters) over the body's balance line.
static const float I_AN_COM[] = { W(1.2f), C(8.0f, 6.6f, 5.4f), A(0.6f), W(1.0f), L(8.0f, 12.4f, 8.0f, 15.4f), L(4.0f, 15.2f, 12.0f, 15.2f), A(1), HI,
                                  D(8.0f, 6.6f, 4.2f), ER, RF(8.0f, 1.0f, 13.0f, 6.6f, 0), RF(3.0f, 6.6f, 8.0f, 12.0f, 0), END };
// Ballistic: the parabola of a jump (orange dots) from ground to ground.
static const float I_AN_BALLISTIC[] = { W(1.3f), L(0.6f, 15.0f, 15.4f, 15.0f), D(14.0f, 12.6f, 1.8f), HI, D(1.6f, 12.6f, 1.1f), D(3.4f, 7.6f, 1.1f),
                                        D(5.6f, 4.4f, 1.1f), D(8.0f, 3.4f, 1.1f), D(10.4f, 4.4f, 1.1f), D(12.4f, 7.6f, 1.1f), END };
// The animator's pie menu: the ring of choices with one picked (orange) and a key in the middle.
static const float I_AN_PIE[] = { W(1.2f), C(8.0f, 8.0f, 6.6f), L(12.67f, 12.67f, 10.5f, 10.5f), L(3.33f, 12.67f, 5.5f, 10.5f),
                                  PG(4, 8.0f, 5.6f, 10.4f, 8.0f, 8.0f, 10.4f, 5.6f, 8.0f), HI,
                                  PF(5, 5.6f, 5.0f, 3.6f, 3.6f, 8.0f, 1.7f, 12.4f, 3.6f, 10.4f, 5.0f), END };

// --- Interpolations: the curve between two keys (orange) on the graph's axes; generated from the easing functions
// (Blender's, Robert Penner's) by tools/gen_anim_icons.py, ease in except Back / Bounce / Elastic (ease out, as Auto).
static const float I_AN_IP_BEZIER[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), W(1.2f), L(2.0f, 13.0f, 7.0f, 13.0f), L(9.0f, 3.0f, 14.0f, 3.0f), D(7.0f, 13.0f, 1.1f), D(9.0f, 3.0f, 1.1f), HI, W(1.8f), PL(15, 2.0f, 13.0f, 2.86f, 12.85f, 3.71f, 12.45f, 4.57f, 11.82f, 5.43f, 11.02f, 6.29f, 10.08f, 7.14f, 9.06f, 8.0f, 8.0f, 8.86f, 6.94f, 9.71f, 5.92f, 10.57f, 4.98f, 11.43f, 4.18f, 12.29f, 3.55f, 13.14f, 3.15f, 14.0f, 3.0f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f), END };
static const float I_AN_IP_LINEAR[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), HI, W(1.8f), PL(15, 2.0f, 13.0f, 2.86f, 12.29f, 3.71f, 11.57f, 4.57f, 10.86f, 5.43f, 10.14f, 6.29f, 9.43f, 7.14f, 8.71f, 8.0f, 8.0f, 8.86f, 7.29f, 9.71f, 6.57f, 10.57f, 5.86f, 11.43f, 5.14f, 12.29f, 4.43f, 13.14f, 3.71f, 14.0f, 3.0f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f), END };
static const float I_AN_IP_SINE[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), W(1.1f), AR(3.8f, 4.0f, 1.5f, 180, 360), AR(6.8f, 4.0f, 1.5f, 0, 180), HI, W(1.8f), PL(15, 2.0f, 13.0f, 2.86f, 12.94f, 3.71f, 12.75f, 4.57f, 12.44f, 5.43f, 12.01f, 6.29f, 11.47f, 7.14f, 10.82f, 8.0f, 10.07f, 8.86f, 9.23f, 9.71f, 8.32f, 10.57f, 7.34f, 11.43f, 6.3f, 12.29f, 5.23f, 13.14f, 4.12f, 14.0f, 3.0f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f), END };
static const float I_AN_IP_QUAD[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), W(1.1f), L(2.4f, 1.8f, 5.0f, 1.8f), L(2.4f, 3.5f, 5.0f, 3.5f), HI, W(1.8f), PL(15, 2.0f, 13.0f, 2.86f, 12.95f, 3.71f, 12.8f, 4.57f, 12.54f, 5.43f, 12.18f, 6.29f, 11.72f, 7.14f, 11.16f, 8.0f, 10.5f, 8.86f, 9.73f, 9.71f, 8.87f, 10.57f, 7.9f, 11.43f, 6.83f, 12.29f, 5.65f, 13.14f, 4.38f, 14.0f, 3.0f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f), END };
static const float I_AN_IP_CUBIC[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), W(1.1f), L(2.4f, 1.8f, 5.0f, 1.8f), L(2.4f, 3.5f, 5.0f, 3.5f), L(2.4f, 5.2f, 5.0f, 5.2f), HI, W(1.8f), PL(15, 2.0f, 13.0f, 2.86f, 13.0f, 3.71f, 12.97f, 4.57f, 12.9f, 5.43f, 12.77f, 6.29f, 12.54f, 7.14f, 12.21f, 8.0f, 11.75f, 8.86f, 11.13f, 9.71f, 10.34f, 10.57f, 9.36f, 11.43f, 8.15f, 12.29f, 6.7f, 13.14f, 4.99f, 14.0f, 3.0f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f), END };
static const float I_AN_IP_QUART[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), W(1.1f), L(2.4f, 1.8f, 5.0f, 1.8f), L(2.4f, 3.5f, 5.0f, 3.5f), L(2.4f, 5.2f, 5.0f, 5.2f), L(2.4f, 6.9f, 5.0f, 6.9f), HI, W(1.8f), PL(15, 2.0f, 13.0f, 2.86f, 13.0f, 3.71f, 13.0f, 4.57f, 12.98f, 5.43f, 12.93f, 6.29f, 12.84f, 7.14f, 12.66f, 8.0f, 12.38f, 8.86f, 11.93f, 9.71f, 11.29f, 10.57f, 10.4f, 11.43f, 9.19f, 12.29f, 7.6f, 13.14f, 5.57f, 14.0f, 3.0f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f), END };
static const float I_AN_IP_QUINT[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), W(1.1f), L(2.4f, 1.8f, 5.0f, 1.8f), L(2.4f, 3.5f, 5.0f, 3.5f), L(2.4f, 5.2f, 5.0f, 5.2f), L(2.4f, 6.9f, 5.0f, 6.9f), L(2.4f, 8.6f, 5.0f, 8.6f), HI, W(1.8f), PL(15, 2.0f, 13.0f, 2.86f, 13.0f, 3.71f, 13.0f, 4.57f, 13.0f, 5.43f, 12.98f, 6.29f, 12.94f, 7.14f, 12.86f, 8.0f, 12.69f, 8.86f, 12.39f, 9.71f, 11.9f, 10.57f, 11.14f, 11.43f, 10.01f, 12.29f, 8.37f, 13.14f, 6.1f, 14.0f, 3.0f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f), END };
static const float I_AN_IP_EXPO[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), W(1.2f), PL(3, 2.6f, 7.0f, 4.4f, 1.8f, 6.2f, 7.0f), HI, W(1.8f), PL(15, 2.0f, 13.0f, 2.86f, 12.98f, 3.71f, 12.97f, 4.57f, 12.96f, 5.43f, 12.93f, 6.29f, 12.88f, 7.14f, 12.81f, 8.0f, 12.69f, 8.86f, 12.49f, 9.71f, 12.16f, 10.57f, 11.62f, 11.43f, 10.74f, 12.29f, 9.29f, 13.14f, 6.9f, 14.0f, 3.0f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f), END };
static const float I_AN_IP_CIRC[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), W(1.1f), C(5.0f, 4.6f, 2.4f), HI, W(1.8f), PL(15, 2.0f, 13.0f, 2.86f, 12.97f, 3.71f, 12.9f, 4.57f, 12.77f, 5.43f, 12.58f, 6.29f, 12.34f, 7.14f, 12.04f, 8.0f, 11.66f, 8.86f, 11.21f, 9.71f, 10.66f, 10.57f, 10.0f, 11.43f, 9.19f, 12.29f, 8.15f, 13.14f, 6.71f, 14.0f, 3.0f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f), END };
static const float I_AN_IP_BACK[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), HI, W(1.8f), PL(29, 2.0f, 13.0f, 2.43f, 13.02f, 2.86f, 13.08f, 3.29f, 13.16f, 3.71f, 13.27f, 4.14f, 13.39f, 4.57f, 13.52f, 5.0f, 13.64f, 5.43f, 13.76f, 5.86f, 13.86f, 6.29f, 13.94f, 6.71f, 13.99f, 7.14f, 14.0f, 7.57f, 13.96f, 8.0f, 13.88f, 8.43f, 13.73f, 8.86f, 13.52f, 9.29f, 13.23f, 9.71f, 12.85f, 10.14f, 12.39f, 10.57f, 11.84f, 11.0f, 11.17f, 11.43f, 10.4f, 11.86f, 9.51f, 12.29f, 8.49f, 12.71f, 7.34f, 13.14f, 6.04f, 13.57f, 4.6f, 14.0f, 3.0f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f), END };
static const float I_AN_IP_BOUNCE[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), HI, W(1.8f), PL(41, 2.0f, 13.0f, 2.3f, 12.95f, 2.6f, 12.81f, 2.9f, 12.57f, 3.2f, 12.24f, 3.5f, 11.82f, 3.8f, 11.3f, 4.1f, 10.68f, 4.4f, 9.97f, 4.7f, 9.17f, 5.0f, 8.27f, 5.3f, 7.28f, 5.6f, 6.19f, 5.9f, 5.01f, 6.2f, 3.74f, 6.5f, 3.3f, 6.8f, 3.9f, 7.1f, 4.4f, 7.4f, 4.81f, 7.7f, 5.12f, 8.0f, 5.34f, 8.3f, 5.47f, 8.6f, 5.5f, 8.9f, 5.43f, 9.2f, 5.28f, 9.5f, 5.02f, 9.8f, 4.67f, 10.1f, 4.23f, 10.4f, 3.69f, 10.7f, 3.06f, 11.0f, 3.27f, 11.3f, 3.48f, 11.6f, 3.6f, 11.9f, 3.62f, 12.2f, 3.55f, 12.5f, 3.38f, 12.8f, 3.12f, 13.1f, 3.09f, 13.4f, 3.15f, 13.7f, 3.12f, 14.0f, 3.0f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f), END };
static const float I_AN_IP_ELASTIC[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), HI, W(1.8f), PL(61, 2.0f, 13.0f, 2.2f, 11.94f, 2.4f, 10.45f, 2.6f, 8.8f, 2.8f, 7.21f, 3.0f, 5.87f, 3.2f, 4.88f, 3.4f, 4.28f, 3.6f, 4.08f, 3.8f, 4.2f, 4.0f, 4.58f, 4.2f, 5.1f, 4.4f, 5.69f, 4.6f, 6.25f, 4.8f, 6.72f, 5.0f, 7.07f, 5.2f, 7.28f, 5.4f, 7.36f, 5.6f, 7.31f, 5.8f, 7.18f, 6.0f, 6.99f, 6.2f, 6.79f, 6.4f, 6.59f, 6.6f, 6.42f, 6.8f, 6.3f, 7.0f, 6.22f, 7.2f, 6.2f, 7.4f, 6.21f, 7.6f, 6.26f, 7.8f, 6.33f, 8.0f, 6.4f, 8.2f, 6.47f, 8.4f, 6.53f, 8.6f, 6.57f, 8.8f, 6.6f, 9.0f, 6.61f, 9.2f, 6.6f, 9.4f, 6.59f, 9.6f, 6.56f, 9.8f, 6.54f, 10.0f, 6.51f, 10.2f, 6.49f, 10.4f, 6.47f, 10.6f, 6.47f, 10.8f, 6.46f, 11.0f, 6.46f, 11.2f, 6.47f, 11.4f, 6.48f, 11.6f, 6.49f, 11.8f, 6.5f, 12.0f, 6.5f, 12.2f, 6.51f, 12.4f, 6.51f, 12.6f, 6.51f, 12.8f, 6.51f, 13.0f, 6.51f, 13.2f, 6.51f, 13.4f, 6.5f, 13.6f, 6.5f, 13.8f, 6.5f, 14.0f, 6.5f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 4.7f, 15.8f, 6.5f, 14.0f, 8.3f, 12.2f, 6.5f), END };
static const float I_AN_IP_CONSTANT[] = { W(1.0f), A(0.55f), L(0.8f, 0.8f, 0.8f, 15.4f), L(0.8f, 15.4f, 15.4f, 15.4f), A(1), HI, W(1.8f), PL(3, 2.0f, 13.0f, 14.0f, 13.0f, 14.0f, 3.0f), PF(4, 2.0f, 11.2f, 3.8f, 13.0f, 2.0f, 14.8f, 0.2f, 13.0f), PF(4, 14.0f, 1.2f, 15.8f, 3.0f, 14.0f, 4.8f, 12.2f, 3.0f), END };
