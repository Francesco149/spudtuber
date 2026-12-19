// lipsync.h - vowels from the microphone
#pragma once
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct LipSync LipSync;
LipSync* lipsync_create(void);
void lipsync_free(LipSync* l);
void lipsync_feed(LipSync* l, const float* samples, int count, int rate); // from the audio thread
void lipsync_get(LipSync* l, float vowel[5], float* loudness);            // a i u e o, from any thread
void lipsync_set_gate(LipSync* l, float gate);   // extra threshold 0..1 above the measured background noise

#ifdef __cplusplus
}
#endif
