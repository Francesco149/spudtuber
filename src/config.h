// config.h - everything the user can set, and its JSON file
#pragma once
#include "cloth.h"
#include "render.h"
#include "rig.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct ViewSettings { float yaw, pitch, distance, fov; vec3 focus; bool framed; } ViewSettings; // orbit around focus (offset from the avatar's head); framed: user or import chose it

typedef struct AvatarPose { char avatar[256]; PoseSettings pose; } AvatarPose;
#define MAX_POSES 32

typedef struct Config {
    char avatar[1024];       // path; empty = the built-in one. Relative paths are from the app's data folder
    char camera[256];        // device name; empty = the first one
    char mic[256];           // device name; empty = the default one; "off"
    char background[1024];   // image path
    int quality;             // 0 potato, 1 low, 2 medium, 3 high, 4 custom
    bool quality_auto;       // nobody chose a preset yet: step down when the PC cannot keep up
    int fps;                 // frame limit
    int track_fps;           // face tracking rate limit
    int track_quality;       // 0..2, face_track.h
    int track_threads;
    int priority;            // against other programs: 0 normal, 1 above normal, 2 high
    bool preview;            // show the camera picture in the panel, behind the points found on the face
    bool spout;              // share the picture with OBS (Windows)
    bool on_top;
    bool hide_hint;          // the "press Tab" line
    bool warudo_asked;       // the import offer has been answered
    int window_w, window_h;
    RigSettings rig;         // rig.pose belongs to the avatar that is open
    AvatarPose poses[MAX_POSES]; int pose_count; // the others, last used first
    ClothSettings cloth;
    RenderSettings render;
    ViewSettings view;
} Config;

void config_default(Config* c);
void config_apply_quality(Config* c, int quality); // sets the graphics and tracking fields of a preset
void config_switch_avatar(Config* c, const char* avatar); // puts the pose of the old one away and takes out the new one's
bool config_load(Config* c, const char* path);     // keeps defaults for whatever is missing
bool config_save(const Config* c, const char* path);
char* config_to_json(const Config* c);             // malloc'd
bool config_from_json(Config* c, const char* text, size_t len);

#ifdef __cplusplus
}
#endif
