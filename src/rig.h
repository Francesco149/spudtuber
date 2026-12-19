// rig.h - turns what the camera and the microphone see into a pose
#pragma once
#include "pendulum.h"
#include "pose.h"
#ifdef __cplusplus
extern "C" {
#endif

// The 52 face shapes, in MediaPipe's order. Left and right are the person's own.
typedef enum FaceShape {
    FS_NEUTRAL, FS_BROW_DOWN_L, FS_BROW_DOWN_R, FS_BROW_INNER_UP, FS_BROW_OUTER_UP_L, FS_BROW_OUTER_UP_R, FS_CHEEK_PUFF,
    FS_CHEEK_SQUINT_L, FS_CHEEK_SQUINT_R, FS_BLINK_L, FS_BLINK_R, FS_LOOK_DOWN_L, FS_LOOK_DOWN_R, FS_LOOK_IN_L, FS_LOOK_IN_R,
    FS_LOOK_OUT_L, FS_LOOK_OUT_R, FS_LOOK_UP_L, FS_LOOK_UP_R, FS_SQUINT_L, FS_SQUINT_R, FS_WIDE_L, FS_WIDE_R, FS_JAW_FORWARD,
    FS_JAW_LEFT, FS_JAW_OPEN, FS_JAW_RIGHT, FS_MOUTH_CLOSE, FS_DIMPLE_L, FS_DIMPLE_R, FS_FROWN_L, FS_FROWN_R, FS_FUNNEL,
    FS_MOUTH_LEFT, FS_LOWER_DOWN_L, FS_LOWER_DOWN_R, FS_PRESS_L, FS_PRESS_R, FS_PUCKER, FS_MOUTH_RIGHT, FS_ROLL_LOWER,
    FS_ROLL_UPPER, FS_SHRUG_LOWER, FS_SHRUG_UPPER, FS_SMILE_L, FS_SMILE_R, FS_STRETCH_L, FS_STRETCH_R, FS_UPPER_UP_L,
    FS_UPPER_UP_R, FS_SNEER_L, FS_SNEER_R, FS_COUNT
} FaceShape;
extern const char* const face_shape_names[FS_COUNT];  // ARKit spelling
int face_shape_find(const char* name);                // -1 if unknown; tolerant of case, separators and _L/_R

extern const char* const human_bone_names[HB_COUNT];  // "Hips", "Left Upper Leg", ... (Unity's, with spaces)
int human_bone_find(const char* name);

typedef struct TrackFrame {  // one tracking result, already in the app's space
    bool tracked;
    vec3 head_pos;           // metres from the camera, +x towards the person's right, +z towards the camera
    quat head_rot;
    float doubt;             // 0..1: how unsure the tracker is that this is a face
    float shape[FS_COUNT];
    float vowel[5];          // a i u e o from the microphone, 0..1
    float voice;             // loudness 0..1
} TrackFrame;

typedef enum PendInputType { PI_HEAD_POS_X, PI_HEAD_POS_Y, PI_HEAD_POS_Z, PI_HEAD_ROT_X, PI_HEAD_ROT_Y, PI_HEAD_ROT_Z, PI_SHAPE, PI_VOICE, PI_COUNT } PendInputType;
typedef enum PendOutputType { PO_ROTATION, PO_POSITION, PO_SCALE } PendOutputType;
#define PD_INPUTS 8
#define PD_BONES 16
#define PD_OUTPUTS 8
#define PD_SHAPES 12
typedef struct PendInput { int type, shape; float weight, mul, add; bool absolute, clamp; float lo, hi; } PendInput;
typedef struct PendOutput { int bone_count, bones[PD_BONES]; char node[96]; int type; vec3 gain, offset; } PendOutput;
typedef struct PendShape { char name[64]; float gain, offset; } PendShape;
typedef struct PendDef {
    char name[64];
    bool enabled;
    float weight, smoothing;  // smoothing in seconds
    int input_count; PendInput inputs[PD_INPUTS];
    int arm_count; PendArm arms[PEND_MAX_ARMS];
    int output_count; PendOutput outputs[PD_OUTPUTS];
    int shape_count; PendShape shapes[PD_SHAPES];
} PendDef;
#define MAX_PENDULUMS 12

typedef struct ShapeCurve { float in0, in1, out0, out1; } ShapeCurve;

typedef enum MouthSource { MOUTH_CAMERA, MOUTH_MIC, MOUTH_BOTH } MouthSource;

typedef struct PoseSettings { // how the avatar stands when nothing moves it; config.h keeps one for each avatar
    float arm_angle, arm_forward, elbow_bend; // degrees; an arm_angle of 0 is the T-pose
    bool arm_clear;          // stop the arms where this avatar's body begins
    float elbow_in;          // which way the elbows bend: 0 forward, 90 across the belly
    float hand_turn;         // + turns the palms to the back
    float hand_lift;         // + bends the hands away from the body
    float fingers;           // how curled, 1 = relaxed
    float shoulders;         // + up
    float uneven;            // 0..1: left and right differ a little, as on living things
    float stance, toes;      // legs apart, toes out, degrees
    float weight;            // -1..1: standing on the left or the right leg
    float back;              // + bends forward
    vec3 bone_offset[HB_COUNT]; // degrees, always added
} PoseSettings;
enum { POSE_PRESETS = 5 };
extern const char* const pose_preset_names[POSE_PRESETS];
void pose_preset(PoseSettings* p, int preset); // 0 is the default; leaves bone_offset alone

typedef struct RigSettings {
    bool mirror;             // behave like a mirror: your left moves the avatar's right
    vec3 head_turn;          // gains on pitch, yaw, roll
    vec3 head_offset;        // degrees added to the head
    vec3 head_move;          // gain on head movement
    float head_move_limit;   // metres
    float body_move;         // 0..1: how much of the head's movement the body leans and steps into
    float slide;             // 0..1: how much of it moves the whole avatar
    bool plant_feet;         // off: the avatar floats along and its legs trail behind
    float leg_trail;         // how far behind: 0 = the legs go along rigidly, 1 = normal
    float body_turn;         // 0..1: the body turns with the head
    float neck_comp, chest_turn, spine_turn; vec3 body_turn_axes;
    vec2 eye_move;           // gains on x, y; 1 = a full glance uses the avatar's whole eye range
    bool eyes_together, blink_together, limit_squint;
    float blink_gain, shape_gain;
    bool clamp_shapes;
    ShapeCurve curve[FS_COUNT];
    float look_head, look_eyes; // 0..1: face the camera
    float smooth_turn, smooth_move, smooth_shape, smooth_eyes, smooth_blink; // seconds
    float steady;            // 0..2: how much calmer head and lids get while the face is turned away from the camera
    PoseSettings pose;
    float idle;              // 0..1 breathing and sway
    bool auto_blink;         // while no face is tracked
    float pendulum_amount; int pendulum_count; PendDef pendulums[MAX_PENDULUMS];
    int mouth_source; float mic_gain;
    vec3 position; float turn, scale; // where the avatar stands
} RigSettings;
void rig_settings_default(RigSettings* s);
void rig_default_pendulums(RigSettings* s);

typedef struct Rig Rig;
Rig* rig_create(const Avatar* a);
void rig_free(Rig* r);
void rig_calibrate(Rig* r);  // take the next tracked second as looking straight ahead
bool rig_is_calibrated(const Rig* r);
void rig_set_expression(Rig* r, int expression, float target); // fades in and out
float rig_expression(const Rig* r, int expression);
void rig_update(Rig* r, const TrackFrame* t, const RigSettings* s, vec3 camera, float dt, Pose* p);
int rig_matched_shapes(const Rig* r);          // how many of the 52 the avatar has itself
bool rig_has_vowels(const Rig* r);
float rig_head_height(const Rig* r);           // metres, at rest
vec3 rig_focus(const Rig* r);                  // where a camera should look by default: the head at rest
float rig_presence(const Rig* r);              // 0..1 tracked weight
const float* rig_shapes(const Rig* r);         // the values after curves and smoothing
vec3 rig_head_euler(const Rig* r);             // tracked head after calibration and gains, degrees
float rig_arm_angle(const Rig* r);             // where the arms hang now: pose.arm_angle, or less when the body is in the way

#ifdef __cplusplus
}
#endif
