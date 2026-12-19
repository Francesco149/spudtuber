// pose.h - the moving state of one avatar: written by the rig and the cloth solver, read by the renderer
#pragma once
#include "avatar.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct MeshSim {     // set by the cloth solver for meshes it simulates
    bool active;
    vec3 *pos, *nrm;         // world space, one per vertex
} MeshSim;

typedef struct Pose {
    const Avatar* avatar;
    vec3* t; quat* r; vec3* s; // local, per node
    mat4* world;             // per node
    quat* world_r;           // world rotation without scale or shear, per node
    float** morph;           // [mesh][morph], 0..1
    uint32_t* morph_rev;     // [mesh], changes whenever a weight of that mesh does
    MeshSim* sim;            // [mesh]
    vec3 root_t; quat root_r; float root_scale;
} Pose;

Pose* pose_create(const Avatar* a);
void pose_free(Pose* p);
void pose_reset(Pose* p);    // rest pose, default shapes
void pose_update_world(Pose* p, int first); // locals -> world for nodes >= first
void pose_update_subtree(Pose* p, int node);
void pose_apply_constraints(Pose* p); // after the rig, before the cloth; needs and updates world matrices
void pose_set_morph(Pose* p, int mesh, int morph, float w);

#ifdef __cplusplus
}
#endif
