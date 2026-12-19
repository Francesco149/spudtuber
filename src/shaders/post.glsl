// post.glsl - background, bloom and the final composite
@ctype mat4 mat4
@ctype vec4 vec4

@vs vs_full
out vec2 uv;
void main() { // one triangle over the whole target, no vertex buffer
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    uv = vec2(p.x, 1.0 - p.y);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
@end

@fs fs_background
layout(binding=0) uniform bg_params {
    vec4 top;        // linear, premultiplied
    vec4 bottom;
    vec4 image;      // x use the image, yz scale, w brightness
};
layout(binding=0) uniform texture2D bg_tex;
layout(binding=0) uniform sampler bg_smp;
in vec2 uv;
out vec4 frag;
void main() {
    vec4 c = mix(top, bottom, uv.y);
    if (image.x > 0.5) c = vec4(texture(sampler2D(bg_tex, bg_smp), (uv - 0.5) * image.yz + 0.5).rgb * image.w, 1.0);
    frag = c;
}
@end

@fs fs_bright
layout(binding=0) uniform bright_params { vec4 bright; }; // x threshold, y knee, zw texel size
layout(binding=0) uniform texture2D src_tex;
layout(binding=0) uniform sampler src_smp;
in vec2 uv;
out vec4 frag;
void main() {
    vec3 c = vec3(0.0);
    for (int i = 0; i < 4; i++) {
        vec2 o = vec2((i & 1) == 0 ? -1.0 : 1.0, i < 2 ? -1.0 : 1.0) * bright.zw;
        c += textureLod(sampler2D(src_tex, src_smp), uv + o, 0.0).rgb * 0.25;
    }
    float l = max(c.r, max(c.g, c.b));
    float s = clamp((l - bright.x) / max(bright.y, 1e-3), 0.0, 1.0);
    frag = vec4(c * s, 1.0);
}
@end

@fs fs_blur
layout(binding=0) uniform blur_params { vec4 dir; }; // xy step in uv
layout(binding=0) uniform texture2D src_tex;
layout(binding=0) uniform sampler src_smp;
in vec2 uv;
out vec4 frag;
void main() { // 9-tap gaussian in 5 bilinear fetches
    vec3 c = textureLod(sampler2D(src_tex, src_smp), uv, 0.0).rgb * 0.2270270;
    c += (textureLod(sampler2D(src_tex, src_smp), uv + dir.xy * 1.3846154, 0.0).rgb + textureLod(sampler2D(src_tex, src_smp), uv - dir.xy * 1.3846154, 0.0).rgb) * 0.3162162;
    c += (textureLod(sampler2D(src_tex, src_smp), uv + dir.xy * 3.2307692, 0.0).rgb + textureLod(sampler2D(src_tex, src_smp), uv - dir.xy * 3.2307692, 0.0).rgb) * 0.0702703;
    frag = vec4(c, 1.0);
}
@end

@fs fs_composite
layout(binding=0) uniform comp_params {
    vec4 adjust;     // x brightness, y contrast, z saturation, w bloom strength
    vec4 texel;      // xy source texel size, z 1 = fxaa, w 1 = show a checkerboard behind transparency
    vec4 opts;       // x 1 = premultiplied alpha out, 0 = straight; y 1 = force opaque; z checker size in px, w pan to the right
};
layout(binding=0) uniform texture2D src_tex;
layout(binding=0) uniform sampler src_smp;
layout(binding=1) uniform texture2D bloom_tex;
in vec2 uv;
out vec4 frag;
vec3 to_srgb(vec3 c) { return mix(c * 12.92, 1.055 * pow(max(c, vec3(0.0031308)), vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)); }
vec4 fetch(vec2 p) { return textureLod(sampler2D(src_tex, src_smp), p, 0.0); }
float luma(vec4 c) { return sqrt(dot(c.rgb, vec3(0.299, 0.587, 0.114))) + c.a * 0.5; } // alpha edges count too
void main() {
    vec2 at = vec2(uv.x - opts.w, uv.y);
    vec4 c = fetch(at);
    if (texel.z > 0.5) { // small FXAA for when multisampling is off
        vec2 t = texel.xy;
        float m = luma(c), nw = luma(fetch(at + vec2(-t.x, -t.y))), ne = luma(fetch(at + vec2(t.x, -t.y)));
        float sw = luma(fetch(at + vec2(-t.x, t.y))), se = luma(fetch(at + vec2(t.x, t.y)));
        float lo = min(m, min(min(nw, ne), min(sw, se))), hi = max(m, max(max(nw, ne), max(sw, se)));
        if (hi - lo > max(0.04, hi * 0.1)) {
            vec2 d = vec2(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
            float r = 1.0 / (min(abs(d.x), abs(d.y)) + max((nw + ne + sw + se) * 0.03125, 0.0078));
            d = clamp(d * r, vec2(-8.0), vec2(8.0)) * t;
            vec4 a = 0.5 * (fetch(at + d * (1.0 / 3.0 - 0.5)) + fetch(at + d * (2.0 / 3.0 - 0.5)));
            vec4 b = a * 0.5 + 0.25 * (fetch(at - d * 0.5) + fetch(at + d * 0.5));
            float lb = luma(b);
            c = (lb < lo || lb > hi) ? a : b;
        }
    }
    vec3 bloom = adjust.w > 0.0 ? textureLod(sampler2D(bloom_tex, src_smp), at, 0.0).rgb * adjust.w : vec3(0.0);
    c.rgb += bloom;
    c.a = clamp(max(c.a, max(bloom.r, max(bloom.g, bloom.b))), 0.0, 1.0); // glow stays visible over nothing
    vec3 s = to_srgb(clamp(c.rgb / max(c.a, 1e-4), 0.0, 1.0));
    s = (s - 0.5) * adjust.y + 0.5;
    s = mix(vec3(dot(s, vec3(0.2126, 0.7152, 0.0722))), s, adjust.z) * adjust.x;
    s = clamp(s, 0.0, 1.0);
    if (texel.w > 0.5) {
        vec2 k = floor(gl_FragCoord.xy / opts.z);
        vec3 bg = mod(k.x + k.y, 2.0) < 0.5 ? vec3(0.20) : vec3(0.26);
        s = mix(bg, s, c.a);
        c.a = 1.0;
    }
    if (opts.y > 0.5) c.a = 1.0;
    frag = vec4(opts.x > 0.5 ? s * c.a : s, c.a);
}
@end

@program background vs_full fs_background
@program bright vs_full fs_bright
@program blur vs_full fs_blur
@program composite vs_full fs_composite
