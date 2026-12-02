// Mocap by video, MC1: a common clock between two devices by an exchange of packets, NTP style (pure, no sockets).
// The PC (local) sends a ping at t0 on its clock; the phone (remote) receives it at t1 and answers at t2 on its own
// clock; the answer arrives at t3 (local). With equal ways out and back:
//   offset = ((t1 - t0) + (t2 - t3)) / 2    (remote clock - local clock)
//   delay  = (t3 - t0) - (t2 - t1)          (round trip on the wire)
// The error of one sample is at most delay / 2, so the estimate uses the quickest samples only (Wi-Fi delays wander
// from 2 to 100+ ms); over a long take the two quartz clocks drift apart by tens of ppm (a few ms per minute), so the
// offset is fitted as a line in local time: remote = local + offset + drift * (local - ref).
#ifndef TLENDER_MOCAP_CLOCK_H
#define TLENDER_MOCAP_CLOCK_H

#include <stdbool.h>

#define MOCAP_CLOCK_SAMPLES 4096 // about an hour at one exchange a second

typedef struct MocapClockSample {
    double t0, t1, t2, t3;
} MocapClockSample;

typedef struct MocapClock {
    int count, next;                          // a ring of the latest samples
    MocapClockSample s[MOCAP_CLOCK_SAMPLES];
    // the estimate (mocap_clock_solve)
    bool valid;
    double offset;    // remote - local at local time ref
    double drift;     // d(remote - local) / d(local): 1e-5 = 10 ppm
    double ref;       // local time the offset is given at
    double error;     // uncertainty (s): half the used round trips over the root of the points, plus the fit's scatter
    double best_delay;
    int used;         // samples the fit used
} MocapClock;

void mocap_clock_reset(MocapClock* c);
// A sample (local t0, t3; remote t1, t2). Discarded when it makes no sense (negative delay, t3 < t0).
bool mocap_clock_add(MocapClock* c, double t0, double t1, double t2, double t3);
// Fits the estimate from the samples: up to 8 stretches of time, the quickest tenth of each (at most 8) averaged into
// a point; the offset from the points, the drift by least squares through them when they span 20 s or more (else 0).
// False with fewer than 3 samples.
bool mocap_clock_solve(MocapClock* c);
double mocap_clock_to_remote(const MocapClock* c, double local);
double mocap_clock_to_local(const MocapClock* c, double remote);

#endif
