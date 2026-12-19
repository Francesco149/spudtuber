// avatar.h - the app's own in-memory avatar. Every importer (glTF/VRM, .warudo) produces one of these; the rig,
// the cloth solver and the renderer only ever see this. All data is in the app's space (base.h: Unity's convention).
#pragma once
#include "base.h"

#ifdef __cplusplus
extern "C" {
#endif

// Humanoid bones, in Unity's HumanBodyBones order so imported bone numbers can be used as they are.
typedef enum HumanBone {
    HB_HIPS, HB_L_UPPER_LEG, HB_R_UPPER_LEG, HB_L_LOWER_LEG, HB_R_LOWER_LEG, HB_L_FOOT, HB_R_FOOT, HB_SPINE, HB_CHEST,
    HB_NECK, HB_HEAD, HB_L_SHOULDER, HB_R_SHOULDER, HB_L_UPPER_ARM, HB_R_UPPER_ARM, HB_L_LOWER_ARM, HB_R_LOWER_ARM,
    HB_L_HAND, HB_R_HAND, HB_L_TOES, HB_R_TOES, HB_L_EYE, HB_R_EYE, HB_JAW,
    HB_L_THUMB1, HB_L_THUMB2, HB_L_THUMB3, HB_L_INDEX1, HB_L_INDEX2, HB_L_INDEX3, HB_L_MIDDLE1, HB_L_MIDDLE2,
    HB_L_MIDDLE3, HB_L_RING1, HB_L_RING2, HB_L_RING3, HB_L_LITTLE1, HB_L_LITTLE2, HB_L_LITTLE3,
    HB_R_THUMB1, HB_R_THUMB2, HB_R_THUMB3, HB_R_INDEX1, HB_R_INDEX2, HB_R_INDEX3, HB_R_MIDDLE1, HB_R_MIDDLE2,
    HB_R_MIDDLE3, HB_R_RING1, HB_R_RING2, HB_R_RING3, HB_R_LITTLE1, HB_R_LITTLE2, HB_R_LITTLE3,
    HB_UPPER_CHEST, HB_COUNT
} HumanBone;

typedef struct AvNode {
    char name[96];
    int parent;         // index into nodes, always smaller than this node's own index; -1 for a root
    vec3 t; quat r; vec3 s; // rest pose, local (a T-pose if the file has one)
} AvNode;

typedef enum AvTexFormat { AV_TEX_RGBA8, AV_TEX_BC1, AV_TEX_BC3, AV_TEX_BC7 } AvTexFormat;
typedef struct AvTexture {
    char name[96];
    AvTexFormat format;
    int w, h, mips;     // mips stored in `data`, largest first, tightly packed, top row first
    bool srgb, repeat_u, repeat_v, linear_filter;
    uint8_t* data;
    size_t size;
} AvTexture;

typedef enum AvAlphaMode { AV_OPAQUE, AV_CUTOUT, AV_BLEND } AvAlphaMode;
typedef enum AvCull { AV_CULL_BACK, AV_CULL_FRONT, AV_CULL_NONE } AvCull;
// One toon material. Importers map their source shader to it.
typedef struct AvMaterial {
    char name[96];
    char source_shader[96];  // what it came from, for the log
    int tex_base, tex_shade, tex_emission, tex_matcap, tex_normal; // texture index or -1
    int tex_outline_mask;    // its red channel switches the outline off where dark; 0 = none, else texture index + 1
    vec4 base_color;         // linear, multiplies tex_base
    vec3 shade_color;        // linear, multiplies tex_shade (tex_base when -1) in shadow
    vec3 emission;           // linear
    vec4 uv_st;              // base texture scale.xy, offset.xy
    AvAlphaMode alpha_mode;
    float cutoff;
    AvCull cull;
    float shade_border;      // where light turns to shade on the half-lambert 0..1 (0.5 = the terminator)
    float shade_softness;    // width of that step, 0 = hard
    float shade_strength;    // 0 = flat/unlit, 1 = full shade colour
    vec3 rim_color; float rim_power; float rim_strength;
    float matcap_strength;   // additive matcap
    float outline_width;     // metres, 0 = none
    vec4 outline_color;
    int render_order;        // lower first (Unity render queue)
    bool unlit;
    bool zwrite;
} AvMaterial;

typedef struct AvVertex {
    vec3 pos, nrm;
    vec2 uv;                 // v = 0 at the top row of the texture
    uint16_t joint[4];       // indices into AvMesh.joints
    float weight[4];         // sums to 1 (all 0 and joint 0 for an unskinned mesh)
} AvVertex;

typedef struct AvMorph {     // sparse: only the vertices it moves
    char name[96];
    int count;
    uint32_t* index;
    vec3* dpos;
    vec3* dnrm;              // NULL when the file has none
} AvMorph;

typedef struct AvSubmesh { int first, count, material; } AvSubmesh; // indices into AvMesh.indices
typedef struct AvMesh {
    char name[96];
    int node;                // the node it hangs on
    bool visible;
    int vertex_count, index_count, submesh_count, joint_count, morph_count;
    AvVertex* vertices;
    uint32_t* indices;       // triangles, clockwise = front (Unity's winding)
    AvSubmesh* submeshes;
    int* joints;             // node indices; joint_count 0 = rigid mesh that follows `node`
    mat4* inv_bind;
    AvMorph* morphs;
    float* morph_default;    // 0..1 per morph
} AvMesh;

typedef enum AvColliderShape { AV_COL_SPHERE, AV_COL_CAPSULE, AV_COL_PLANE } AvColliderShape;
typedef struct AvCollider {
    char name[96];
    int node;
    AvColliderShape shape;
    vec3 a, b;               // node-local: centre (sphere), the two end centres (capsule), point and normal (plane)
    float ra, rb;            // radii at a and b
    bool inside;             // keep particles inside instead of outside
} AvCollider;

// A value along a chain, root (0) to tip (1), baked.
#define AV_CURVE_N 16
typedef struct AvCurve { float v[AV_CURVE_N]; } AvCurve;
static inline AvCurve av_curve_const(float x) { AvCurve c; for (int i = 0; i < AV_CURVE_N; i++) c.v[i] = x; return c; }
static inline float av_curve_at(const AvCurve* c, float t) {
    float f = clamp01(t) * (AV_CURVE_N - 1); int i = (int)f; if (i > AV_CURVE_N - 2) i = AV_CURVE_N - 2;
    return lerpf(c->v[i], c->v[i + 1], f - (float)i);
}

typedef enum AvClothType {
    AV_CLOTH_BONE,           // chains of bones swing as cloth, their roots are pinned
    AV_CLOTH_BONE_SPRING,    // the root bones themselves move on a spring (bust, belly, cheeks)
    AV_CLOTH_MESH,           // the vertices of a mesh are simulated
    AV_CLOTH_VRM_SPRING      // a VRM spring bone chain: damping = drag, angle_restore = stiffness, radius, gravity
} AvClothType;
typedef enum AvPaint { // what the avatar's maker painted on a point: one of the first three, and flags
    AV_PAINT_NONE = 0, AV_PAINT_FIXED = 1, AV_PAINT_MOVE = 2, AV_PAINT_KIND = 3, AV_PAINT_NO_LIMITS = 8, AV_PAINT_NO_COLLISION = 16
} AvPaint;

typedef struct AvCloth {
    char name[96];
    bool enabled;
    AvClothType type;
    int connection;          // bone cloth: 0 line, 1 automatic mesh, 2 sequential loop mesh, 3 sequential non-loop mesh
    int root_count; int* roots;         // nodes (bone types)
    int joint_count; int* joints;       // VRM 1.0 springs: the exact chain, root first (roots unused then)
    int mesh_count; int* meshes;        // AvMesh indices (mesh type)
    int collider_count; int* colliders; // AvCollider indices
    int collision_mode;      // 0 off, 1 points, 2 edges
    int skip_count; int* skip;          // nodes to leave alone, with everything below them
    int node;                // the component's own node: how it moves is the character's movement, the rest is local; -1 = no difference
    bool common_depth;       // depth counts along the longest chain of the whole cloth, not along each chain
    // painted points in the model's rest space, one AvPaint each: the vertices of a mesh, or the bones themselves
    int paint_count; vec3* paint_pos; uint8_t* paint_attr;
    float reduce_simple, reduce_shape; // mesh reduction distances as fractions of the mesh size, 0 = none

    float blend;             // 0..1 simulated vs. animated
    float gravity; vec3 gravity_dir; float gravity_falloff; // falloff: gravity fades when the rest pose hangs the same way
    AvCurve damping, radius;
    float world_inertia, move_smoothing, move_speed_limit, rot_speed_limit; // limits: m/s and deg/s, < 0 = none
    float local_inertia, local_move_limit, local_rot_limit, depth_inertia, centrifugal, particle_speed_limit;
    AvCurve distance_stiffness; float tether_compression; float bend_stiffness;
    bool use_angle_restore; AvCurve angle_restore; float angle_velocity_attenuation; float angle_gravity_falloff;
    bool use_angle_limit; AvCurve angle_limit; float angle_limit_stiffness; // degrees
    bool use_max_distance; AvCurve max_distance;
    bool use_backstop; float backstop_radius; AvCurve backstop_distance; float motion_stiffness;
    float friction;
    float spring_power, spring_limit, spring_normal_ratio, spring_noise;
    float wind_influence;
    float rotational_interpolation, root_rotation, anim_pose_ratio;
    int normal_axis;         // which bone axis points outwards: 0..5 = +X +Y +Z -X -Y -Z
    bool radial_normals;     // outwards = away from the middle of the cloth instead (hair around a head)
} AvCloth;

// A named facial expression that sets several morphs (VRM expressions).
typedef struct AvExprBind { int mesh, morph; float weight; } AvExprBind;
typedef struct AvExpression { char name[64]; int count; AvExprBind* binds; bool binary; } AvExpression;

// A node that copies part of another one's rotation (twist bones). VRM 1.0 constraints.
typedef enum AvConstraintType { AV_CONSTRAINT_ROTATION, AV_CONSTRAINT_ROLL, AV_CONSTRAINT_AIM } AvConstraintType;
typedef struct AvConstraint { AvConstraintType type; int node, source; vec3 axis; float weight; } AvConstraint;

typedef struct Avatar {
    char name[96], author[96], license[160];
    char source[16];         // "vrm0", "vrm1", "gltf", "warudo"
    int node_count; AvNode* nodes;
    int human[HB_COUNT];     // node index or -1
    int texture_count; AvTexture* textures;
    int material_count; AvMaterial* materials;
    int mesh_count; AvMesh* meshes;
    int collider_count; AvCollider* colliders;
    int cloth_count; AvCloth* cloths;
    int expression_count; AvExpression* expressions;
    int constraint_count; AvConstraint* constraints;
    vec3 eye_offset;         // from the head bone to between the eyes, model space; zero = unknown
    vec2 eye_range;          // how far its maker lets the eye bones turn: up and down, sideways, degrees; zero = unknown
} Avatar;

Avatar* avatar_load(const char* path, char* err, size_t err_cap);      // picks the importer by content
Avatar* avatar_load_memory(const uint8_t* data, size_t size, const char* name, char* err, size_t err_cap);
void avatar_free(Avatar* a);
int avatar_find_node(const Avatar* a, const char* name);               // -1 if missing

// importers (path is for messages; data stays owned by the caller and may be read-only)
Avatar* import_gltf(const uint8_t* data, size_t size, const char* path, char* err, size_t err_cap);
Avatar* import_warudo(const uint8_t* data, size_t size, const char* path, char* err, size_t err_cap);

#ifdef __cplusplus
}
#endif
