// tracker.h - the camera and face tracking, on their own thread
#pragma once
#include "capture.h"
#include "rig.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef enum TrackerState { TS_OFF, TS_OPENING, TS_NO_CAMERA, TS_NO_PICTURE, TS_BLACK, TS_NO_FACE, TS_TRACKING } TrackerState;
typedef struct TrackerStatus {
    TrackerState state;
    char message[256];       // why there is no camera, or what it delivers
    float camera_fps, track_fps, ms;
    int cam_w, cam_h;
} TrackerStatus;
#define PREVIEW_W 240
typedef enum TrackerView { VIEW_NONE, VIEW_POINTS, VIEW_PICTURE } TrackerView; // what the panel shows: the points found on the face, alone or on the camera picture
typedef struct Preview { uint32_t serial; int w, h; uint8_t rgba[PREVIEW_W * PREVIEW_W * 4]; } Preview;

void tracker_start(const void* model, size_t size);
void tracker_stop(void);
void tracker_configure(const char* camera, int fps, int quality, int threads, int view); // any time; reopens when needed
void tracker_rescan(void);                           // list the cameras again
int tracker_cameras(CamDevice* out, int cap);        // the last list
bool tracker_get(TrackFrame* f, double* age);        // the newest result; false before the first one. Leaves the voice fields alone
void tracker_status(TrackerStatus* s);
bool tracker_preview(Preview* p);                    // true when there is a newer picture than p->serial

#ifdef __cplusplus
}
#endif
