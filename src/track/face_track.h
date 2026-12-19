// face_track.h - one face per video frame: 52 blendshapes, head pose and 478 landmarks, with the results of
// MediaPipe's FaceLandmarker (Tasks API, video mode, one face, default options) and none of its dependencies. One
// difference: a face that was lost is looked for again in the same picture, not only in the next.
#pragma once
#include "../base.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FaceTracker FaceTracker;
typedef struct FaceResult {
    bool detected;             // a face is being tracked this frame; when false everything below is 0
    float presence;            // landmark model's face score 0..1 (also set on the frame that loses the face)
    float blendshapes[52];     // MediaPipe's order, [0] = _neutral
    float matrix[16];          // facial transformation matrix, column-major, MediaPipe's convention
                               // (right-handed, cm, camera at the origin looking down -Z)
    float landmarks[478 * 3];  // x, y in 0..1 of the image, z in the scale of x
    float ms_detect, ms_landmarks, ms_blendshapes; // time spent; crop, filter and pose count as landmarks
} FaceResult;

// blob: assets/face.spud (tools/track/convert.py), not kept. threads includes the caller; 1 creates none.
// NULL with a message in err when the blob is damaged.
FaceTracker* face_tracker_create(const void* blob, size_t size, int threads, char* err, size_t err_cap);
// One frame, top row first. t_seconds must grow from frame to frame. Returns out->detected.
bool face_tracker_process(FaceTracker* t, const uint8_t* pixels, int w, int h, int stride, int bytes_per_pixel, bool bgr,
                          double t_seconds, FaceResult* out);
// 0 = fastest .. 2 = exact MediaPipe. All levels are the same today: the one thing that could be skipped, the blendshape
// model, is a sixth of a frame, so running it every other frame would save 8% and make expressions lag. To halve the
// load, pass in every second camera frame instead; the smoothing goes by time, not by frame.
void face_tracker_set_quality(FaceTracker* t, int level);
void face_tracker_reset(FaceTracker* t);  // forget the face: the next frame starts with the detector
void face_tracker_destroy(FaceTracker* t);
const char* face_tracker_cpu(void);       // the kernels in use: "avx2", "avx", "sse2", "neon" or "c"
extern const char* const face_blendshape_names[52];

#ifdef __cplusplus
}
#endif
