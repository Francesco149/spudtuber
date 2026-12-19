// cloth.h - hair, skirts, ribbons and everything else that swings (position-based dynamics on the CPU)
#pragma once
#include "pose.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct ClothSettings {
    bool enabled;
    float amount;            // 0..1: how much of the simulated motion shows
    float stiffness, damping, gravity; // multipliers on the avatar's own values
    float wind;              // 0..1
    int hz;                  // simulation rate: 90 is the reference, 45 the cheap setting
} ClothSettings;

typedef struct ClothSim ClothSim;
ClothSim* cloth_create(const Avatar* a);
void cloth_free(ClothSim* c);
void cloth_reset(ClothSim* c);                    // start again from the current pose at the next update
void cloth_update(ClothSim* c, Pose* p, const ClothSettings* s, float dt); // after the rig; needs world matrices
int cloth_particles(const ClothSim* c);
float cloth_ms(const ClothSim* c);

#ifdef __cplusplus
}
#endif
