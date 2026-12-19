// capture.h - pictures from a camera. "file:<path>.y4m" plays a raw video file instead, for tests.
#pragma once
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct CamDevice { char name[128]; char id[512]; } CamDevice;
typedef struct CamFrame { const uint8_t* pixels; int w, h, stride, bpp; bool bgr; double time; } CamFrame; // valid until the next read

int capture_list(CamDevice* out, int cap);                    // may take a while; call off the main thread
typedef struct Capture Capture;
Capture* capture_open(const char* name, int want_fps, char* err, size_t err_cap); // by name or id; "" = the first one
int capture_read(Capture* c, CamFrame* f, int timeout_ms);    // 1 = new picture, 0 = none yet, -1 = the camera is gone
void capture_info(const Capture* c, char* out, size_t cap);   // "PS3 Eye, 640x480 60 fps YUY2"
void capture_close(Capture* c);

// implemented per system
int cam_list(CamDevice* out, int cap);
void* cam_open(const CamDevice* d, int want_fps, char* err, size_t err_cap, char* info, size_t info_cap);
int cam_read(void* cam, CamFrame* f, int timeout_ms);
void cam_close(void* cam);

// conversions shared by the systems; dst is tightly packed BGR
void convert_yuy2(const uint8_t* src, int w, int h, int stride, bool uyvy, uint8_t* dst);
void convert_420(const uint8_t* y, int ys, const uint8_t* u, const uint8_t* v, int uvs, int uv_step, int w, int h, bool full_range, uint8_t* dst);

#ifdef __cplusplus
}
#endif
