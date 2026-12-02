// The tongue of the video mocap's face: ARKit's tongueOut, which the face network (MediaPipe's blendshapes) does not
// give. Measured from the image around the mouth the face points outline, against the skin of the cheeks: how much of
// the opening is a light pink surface (the tongue come forward: the inside of a mouth is dark, the teeth white) and how
// much tongue-red lies around the lower lip, outside it (the tongue hanging out, to a side or down), with the mouth
// open. Approximate: tuned on one webcam take, no network of its own. Pure: the PC and Android.
#ifndef TLENDER_MOCAP_TONGUE_H
#define TLENDER_MOCAP_TONGUE_H

#include <stdbool.h>
#include <stdint.h>

#include "mocap_nn.h" // MocapImage, MocapFace2D

typedef struct MfTongueFeat {
    bool ok;
    float open;        // the inner lips' gap over the mouth's width
    float inner_pink;  // the opening's share that is light pink (a tongue forward; not the dark inside nor the teeth)
    float inner_area;  // the opening's area over the mouth's width squared
    float ring_pink;   // around the lower lip, outside it: the share redder than the skin (the tongue hanging over it)
} MfTongueFeat;

// One frame: the image and the face network's points on it (pixels). False when the mouth is not in the image.
bool mf_tongue_measure(const MocapImage* im, const MocapFace2D* f, MfTongueFeat* out);
// The take's tongueOut (0..1) per frame from its features (frames with ok false get 0).
void mf_tongue_solve(const MfTongueFeat* feat, int n, float* tongue_out);

#endif
