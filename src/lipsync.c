#include "lipsync.h"
struct LipSync { int x; };
LipSync* lipsync_create(void) { return XNEW(LipSync); }
void lipsync_free(LipSync* l) { free(l); }
void lipsync_feed(LipSync* l, const float* s, int n, int r) { (void)l; (void)s; (void)n; (void)r; }
void lipsync_get(LipSync* l, float v[5], float* loud) { (void)l; for (int i = 0; i < 5; i++) v[i] = 0; *loud = 0; }
void lipsync_set_gate(LipSync* l, float g) { (void)l; (void)g; }
