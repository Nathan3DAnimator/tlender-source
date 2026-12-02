// The phone's orientation for the virtual camera (vcam.h): Android's game rotation vector (gyroscope + accelerometer,
// Z up against gravity, no compass so no magnetic jumps; the rotation vector when the phone lacks it), read on a
// thread of its own at ~100 Hz. The PC has no such sensor: open gives NULL there.
#ifndef TLENDER_VCAM_SENSOR_H
#define TLENDER_VCAM_SENSOR_H

#include <stdbool.h>

typedef struct VcamSensor VcamSensor;

VcamSensor* vcam_sensor_open(char* err, int err_cap);
void vcam_sensor_close(VcamSensor* s);
// The device frame's latest rotation (w, x, y, z) in the sensor's world; false before the first reading
bool vcam_sensor_read(VcamSensor* s, float q[4], double* time);
// The sensor's name ("" when none)
const char* vcam_sensor_name(const VcamSensor* s);
// How far the screen is turned from the device's natural orientation (0, 90, 180, 270; the main thread). 0 on the PC.
int vcam_display_rotation(void);

#endif
