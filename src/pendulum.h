// pendulum.h - a chain of hanging arms whose top is moved by a tracking value; the sway of its tip drives bones or
// face shapes (the springy blink, loose arms). Parameters keep the meaning they have in Warudo's pendulum profiles.
#pragma once
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif

#define PEND_MAX_ARMS 8
typedef struct PendArm { float length, mass, drag, spring, damping, gravity; } PendArm; // the UI's units
typedef struct Pendulum {
    int n;
    float th[PEND_MAX_ARMS], om[PEND_MAX_ARMS]; // absolute angle from hanging straight down, and its speed
    float root, smooth, smooth_vel;
} Pendulum;
void pendulum_reset(Pendulum* p, float input);
// moves the top to `input` (smoothed over smooth_time seconds) and returns the x of the last arm's end
float pendulum_step(Pendulum* p, const PendArm* arms, int n, float input, float smooth_time, float dt);

#ifdef __cplusplus
}
#endif
