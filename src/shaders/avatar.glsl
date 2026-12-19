// avatar.glsl - the toon material, its outline and a cheaper variant. Compiled by tools/shaders.sh (sokol-shdc).
@ctype mat4 mat4
@ctype vec4 vec4

@block skin
// Skinning matrices as rows of 3x4 matrices in a float texture: no uniform size limit, works on D3D10-class GPUs.
@image_sample_type bone_tex unfilterable_float
layout(binding=0) uniform texture2D bone_tex;
@sampler_type bone_smp nonfiltering
layout(binding=0) uniform sampler bone_smp;
const int BONES_PER_ROW = 340;

void bone_rows(int i, out vec4 r0, out vec4 r1, out vec4 r2) {
    ivec2 p = ivec2((i % BONES_PER_ROW) * 3, i / BONES_PER_ROW);
    r0 = texelFetch(sampler2D(bone_tex, bone_smp), p, 0);
    r1 = texelFetch(sampler2D(bone_tex, bone_smp), p + ivec2(1, 0), 0);
    r2 = texelFetch(sampler2D(bone_tex, bone_smp), p + ivec2(2, 0), 0);
}
void skin(vec3 pos, vec3 nrm, ivec4 joint, vec4 weight, int base, out vec3 wpos, out vec3 wnrm) {
    if (base < 0) { wpos = pos; wnrm = nrm; return; } // already in world space (simulated cloth)
    vec4 a0, a1, a2, b0, b1, b2, c0, c1, c2, d0, d1, d2;
    bone_rows(base + joint.x, a0, a1, a2);
    bone_rows(base + joint.y, b0, b1, b2);
    bone_rows(base + joint.z, c0, c1, c2);
    bone_rows(base + joint.w, d0, d1, d2);
    vec4 r0 = a0 * weight.x + b0 * weight.y + c0 * weight.z + d0 * weight.w;
    vec4 r1 = a1 * weight.x + b1 * weight.y + c1 * weight.z + d1 * weight.w;
    vec4 r2 = a2 * weight.x + b2 * weight.y + c2 * weight.z + d2 * weight.w;
    vec4 p = vec4(pos, 1.0);
    wpos = vec3(dot(r0, p), dot(r1, p), dot(r2, p));
    wnrm = vec3(dot(r0.xyz, nrm), dot(r1.xyz, nrm), dot(r2.xyz, nrm));
}
@end

@vs vs_avatar
@include_block skin
layout(binding=0) uniform vs_params {
    mat4 view_proj;
    vec4 eye_base;      // xyz camera position, w first bone, -1 = no skinning
    vec4 uv_st;
    vec4 outline;       // x width in metres, y screen-space widening per metre of distance, zw unused
};
in vec3 pos;
in vec4 nrm;
in vec2 uv;
in uvec4 joint;
in vec4 weight;
out vec3 v_pos;
out vec3 v_nrm;
out vec2 v_uv;
void main() {
    vec3 p, n;
    skin(pos, nrm.xyz, ivec4(joint), weight, int(eye_base.w), p, n);
    v_nrm = normalize(n + vec3(1e-6));
    v_pos = p;
    v_uv = uv * uv_st.xy + uv_st.zw;
    gl_Position = view_proj * vec4(p, 1.0);
}
@end

@vs vs_outline
@include_block skin
layout(binding=0) uniform vs_params {
    mat4 view_proj;
    vec4 eye_base;
    vec4 uv_st;
    vec4 outline;
};
in vec3 pos;
in vec4 nrm;
in vec2 uv;
in uvec4 joint;
in vec4 weight;
out vec2 v_uv;
void main() {
    vec3 p, n;
    skin(pos, nrm.xyz, ivec4(joint), weight, int(eye_base.w), p, n);
    n = normalize(n + vec3(1e-6));
    float dist = length(p - eye_base.xyz);
    p += n * max(outline.x, outline.y * dist); // never thinner than about a pixel
    v_uv = uv * uv_st.xy + uv_st.zw;
    gl_Position = view_proj * vec4(p, 1.0);
}
@end

@block material
layout(binding=1) uniform fs_params {
    vec4 base_color;
    vec4 shade_color;   // w: strength
    vec4 emission;      // w: 1 = has an emission texture
    vec4 rim;           // rgb * strength, w power
    vec4 shade;         // x border, y softness, z matcap strength, w alpha cutoff (< 0: none)
    vec4 flags;         // x unlit, y has a shade texture, z writes alpha (1 for blended, 0 = opaque), w alpha-to-coverage
    vec4 light_dir;     // towards the light
    vec4 light_color;
    vec4 ambient;
    vec4 eye;
    vec4 cam_right;
    vec4 cam_up;
    vec4 inside;        // w > 0: faces seen from behind get this colour, the outline's, as it is not drawn; w - 1: how much of the base texture it takes on
};
layout(binding=1) uniform texture2D base_tex;
layout(binding=1) uniform sampler base_smp;
in vec3 v_pos;
in vec3 v_nrm;
in vec2 v_uv;
out vec4 frag;

float cut_alpha(float a) {
    if (shade.w >= 0.0) {
        if (flags.w > 0.5) { // sharpened so multisampling gives a one-pixel soft edge
            a = clamp((a - shade.w) / max(fwidth(a), 1e-4) + 0.5, 0.0, 1.0);
            if (a <= 0.0) discard;
        } else {
            if (a < shade.w) discard;
            a = 1.0;
        }
    }
    return a;
}
@end

@fs fs_toon
@include_block material
layout(binding=2) uniform texture2D shade_tex;
layout(binding=3) uniform texture2D emission_tex;
layout(binding=4) uniform texture2D matcap_tex;
void main() {
    vec4 base = texture(sampler2D(base_tex, base_smp), v_uv) * base_color;
    float alpha = cut_alpha(base.a);
    if (inside.w > 0.5 && !gl_FrontFacing) { frag = vec4(inside.rgb * mix(vec3(1.0), base.rgb, inside.w - 1.0), 1.0); return; }
    vec3 n = normalize(v_nrm) * (gl_FrontFacing ? 1.0 : -1.0);
    vec3 v = normalize(eye.xyz - v_pos);
    vec3 shaded = (flags.y > 0.5 ? texture(sampler2D(shade_tex, base_smp), v_uv).rgb * base_color.rgb : base.rgb) * shade_color.rgb;
    float h = dot(n, light_dir.xyz) * 0.5 + 0.5;
    float w = max(shade.y * 0.5, fwidth(h) * 0.5 + 1e-4);
    float lit = smoothstep(shade.x - w, shade.x + w, h);
    vec3 c = mix(mix(base.rgb, shaded, shade_color.w), base.rgb, lit) * light_color.rgb + base.rgb * ambient.rgb;
    float f = pow(clamp(1.0 - abs(dot(n, v)), 0.0, 1.0), max(rim.w, 0.01));
    c += rim.rgb * f * (light_color.rgb + ambient.rgb);
    if (shade.z > 0.0) {
        vec2 m = vec2(dot(n, cam_right.xyz), -dot(n, cam_up.xyz)) * 0.495 + 0.5;
        c += texture(sampler2D(matcap_tex, base_smp), m).rgb * shade.z;
    }
    c = mix(c, base.rgb, flags.x);
    c += emission.rgb * (emission.w > 0.5 ? texture(sampler2D(emission_tex, base_smp), v_uv).rgb : vec3(1.0));
    alpha = mix(1.0, alpha, flags.z);
    frag = vec4(min(c, vec3(4.0)) * alpha, alpha);
}
@end

@fs fs_lite
@include_block material
void main() { // for very weak GPUs: one texture, two tones
    vec4 base = texture(sampler2D(base_tex, base_smp), v_uv) * base_color;
    float alpha = cut_alpha(base.a);
    if (inside.w > 0.5 && !gl_FrontFacing) { frag = vec4(inside.rgb * mix(vec3(1.0), base.rgb, inside.w - 1.0), 1.0); return; }
    vec3 n = v_nrm * (gl_FrontFacing ? 1.0 : -1.0);
    float lit = clamp((dot(n, light_dir.xyz) * 0.5 + 0.5 - shade.x) / max(shade.y, 0.02) + 0.5, 0.0, 1.0);
    vec3 tone = mix(mix(vec3(1.0), shade_color.rgb, shade_color.w), vec3(1.0), lit) * light_color.rgb + ambient.rgb;
    vec3 c = base.rgb * mix(tone, vec3(1.0), flags.x) + (emission.w > 0.5 ? vec3(0.0) : emission.rgb);
    alpha = mix(1.0, alpha, flags.z);
    frag = vec4(c * alpha, alpha);
}
@end

@fs fs_outline
layout(binding=1) uniform ol_params {
    vec4 color;       // rgb colour, w: how much of the base texture it takes on
    vec4 light;
    vec4 cut;         // x cutoff (< 0: none), y 1 = has a mask
};
layout(binding=1) uniform texture2D base_tex;
layout(binding=2) uniform texture2D mask_tex;
layout(binding=1) uniform sampler base_smp;
in vec2 v_uv;
out vec4 frag;
void main() {
    if (cut.y > 0.5 && texture(sampler2D(mask_tex, base_smp), v_uv).r < 0.3) discard;
    vec4 base = texture(sampler2D(base_tex, base_smp), v_uv);
    if (cut.x >= 0.0 && base.a < cut.x) discard;
    frag = vec4(mix(color.rgb, color.rgb * base.rgb, color.w) * light.rgb, 1.0);
}
@end

@program toon vs_avatar fs_toon
@program lite vs_avatar fs_lite
@program outline vs_outline fs_outline
