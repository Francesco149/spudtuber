// lipsync.h - vowels from the microphone, without any calibration
#pragma once
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif

#define LIPS_BANDS 24
typedef struct LipSync LipSync;
LipSync* lipsync_create(void);
void lipsync_free(LipSync* l);
void lipsync_feed(LipSync* l, const float* samples, int count, int rate); // from the audio thread
void lipsync_get(LipSync* l, float vowel[5], float* loudness);            // a i u e o, from any thread
// the spectrum the classifier sees, for tools/lips/train.py: `count` samples around one moment -> log band energies
// with the mean taken out; returns the loudness in dB
float lipsync_features(const float* samples, int count, int rate, float out[LIPS_BANDS]);

#ifdef __cplusplus
}
#endif
