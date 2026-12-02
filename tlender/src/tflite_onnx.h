// TFLite -> ONNX, for the official MediaPipe models (face detector, face landmarks, blendshapes; Apache 2.0) the mocap
// downloads from Google: converted on the user's machine once (mocap_models.c), then run by the ONNX Runtime like
// every other network (nn_runtime.c: DirectML on the PC, NNAPI/XNNPACK on Android). No UI; also in the tests.
//
// The graph keeps TFLite's layout (NHWC): the convolutions and pools get a transpose before and after, which the
// runtime's optimizer folds. FP16 weights (DEQUANTIZE of a constant) become FP32. The batch is free: the first
// dimension of the inputs is "N" and the ops that pin it to 1 (reshape, slices, a constant concatenated) follow it.
// Supported ops: the ones the face models use (CONV_2D, DEPTHWISE_CONV_2D, MAX/AVERAGE_POOL_2D, ADD, SUB, MUL, DIV,
// SQUARED_DIFFERENCE, PRELU, RELU, RELU6, LOGISTIC, TANH, NEG, SQRT, RSQRT, HARD_SWISH, PAD, RESHAPE, CONCATENATION,
// MEAN, SUM, STRIDED_SLICE, TRANSPOSE, DEQUANTIZE), RESIZE_BILINEAR (the pose landmarks of MC6, the palm detector of
// MC8) and FULLY_CONNECTED (the hands: MC8); any other one fails with its name.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The .tflite bytes to an ONNX model (malloc'd into *out). False with the reason.
bool tflite_to_onnx(const uint8_t* tfl, size_t n, uint8_t** out, size_t* out_n, char* err, size_t cap);
