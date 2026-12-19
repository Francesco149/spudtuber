// material_map.c - Unity materials to the app's one toon material, by shader family. What has no counterpart in
// AvMaterial is approximated or logged, never silently wrong.
#include "unity_import.h"

typedef struct Props {
    UVal floats, ints, colors, textures, defaults; // defaults: the shader's property list
    char shader[96];
    int queue;             // -1: the shader's own
    char queue_tag[32], type_tag[32];
    UVal keywords, loose_keywords;
} Props;

static bool pair_find(const UVal* list, const char* name, UVal* second) { // saved properties are (name, value) pairs
    for (int i = 0; i < u_len(list, NULL); i++) {
        UVal e = u_at(list, i);
        if (!strcmp(u_str(&e, "first"), name)) return u_get(&e, "second", second);
    }
    return false;
}
static bool shader_prop(const Props* p, const char* name, UVal* out) {
    for (int i = 0; i < u_len(&p->defaults, NULL); i++) {
        *out = u_at(&p->defaults, i);
        if (!strcmp(u_str(out, "m_Name"), name)) return true;
    }
    return false;
}
static bool has(const Props* p, const char* name) { UVal v; return pair_find(&p->floats, name, &v) || pair_find(&p->ints, name, &v); }
static float num(const Props* p, const char* name, float missing) {
    UVal v;
    if (pair_find(&p->floats, name, &v) || pair_find(&p->ints, name, &v)) return (float)u_float(&v, NULL, missing);
    return shader_prop(p, name, &v) ? (float)u_float(&v, "m_DefValue[0]", missing) : missing;
}
static int whole(const Props* p, const char* name, float missing) { return (int)clampf(num(p, name, missing), -1e6f, 1e6f); }
static bool on(const Props* p, const char* name) { return num(p, name, 0) > 0.5f; }
// Linear. Unity stores colours as the picker shows them (sRGB), except those the shader marks as HDR.
static vec4 color(const Props* p, const char* name, vec4 missing) {
    UVal v, d;
    vec4 c = missing;
    bool known = shader_prop(p, name, &d), hdr = known ? (u_int(&d, "m_Flags", 0) & 16) != 0 : starts_with(name, "_Emission");
    if (pair_find(&p->colors, name, &v)) {
        c.x = (float)u_float(&v, "r", 1); c.y = (float)u_float(&v, "g", 1); c.z = (float)u_float(&v, "b", 1); c.w = (float)u_float(&v, "a", 1);
    } else if (known) {
        c.x = (float)u_float(&d, "m_DefValue[0]", 1); c.y = (float)u_float(&d, "m_DefValue[1]", 1);
        c.z = (float)u_float(&d, "m_DefValue[2]", 1); c.w = (float)u_float(&d, "m_DefValue[3]", 1);
    } else return missing;
    c.x = maxf(c.x, 0); c.y = maxf(c.y, 0); c.z = maxf(c.z, 0);
    if (!hdr) { c.x = srgb_linear(c.x); c.y = srgb_linear(c.y); c.z = srgb_linear(c.z); }
    c.w = clamp01(c.w);
    return c;
}
static const vec4 WHITE = {1, 1, 1, 1}, BLACK = {0, 0, 0, 1};
static vec3 rgb(vec4 c) { return v3(c.x, c.y, c.z); }
static float lum(vec3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }
static int64_t texture_id(const Props* p, const char* name) { UVal v; return pair_find(&p->textures, name, &v) ? u_ref(&v, "m_Texture") : 0; }
static int tex(Import* im, const Props* p, const char* name) { return texture_request(im, texture_id(p, name), false); }
static int tex_sphere(Import* im, const Props* p, const char* name) { return texture_request(im, texture_id(p, name), true); }
static vec4 scale_offset(const Props* p, const char* name) {
    UVal v;
    vec4 r = {1, 1, 0, 0};
    if (!pair_find(&p->textures, name, &v)) return r;
    r.x = (float)u_float(&v, "m_Scale.x", 1); r.y = (float)u_float(&v, "m_Scale.y", 1);
    r.z = (float)u_float(&v, "m_Offset.x", 0); r.w = (float)u_float(&v, "m_Offset.y", 0);
    return r;
}
static bool keyword(const Props* p, const char* name) {
    for (int k = 0; k < 2; k++) {
        const UVal* l = k ? &p->loose_keywords : &p->keywords;
        for (int i = 0; i < u_len(l, NULL); i++) { UVal e = u_at(l, i); if (!strcmp(u_str(&e, NULL), name)) return true; }
        if (l->kind == U_STRING && strstr(l->v.s, name)) return true; // older files: one string
    }
    return false;
}
static AvCull cull(const Props* p, const char* name) {
    int c = whole(p, name, 2);
    return c == 0 ? AV_CULL_NONE : c == 1 ? AV_CULL_FRONT : AV_CULL_BACK;
}
static void base(Import* im, const Props* p, AvMaterial* m, const char* texture, const char* col) {
    m->tex_base = tex(im, p, texture);
    m->uv_st = scale_offset(p, texture);
    m->base_color = color(p, col, WHITE);
}
static void emission(Import* im, const Props* p, AvMaterial* m, const char* map, float strength) {
    m->emission = v3_mul(rgb(color(p, "_EmissionColor", BLACK)), strength);
    if (lum(m->emission) > 0) m->tex_emission = tex(im, p, map);
}
// The app's rim is colour * (1 - facing)^power. Other shaders cut the rim at a border; this is the power that is
// half as bright at the same place. `facing`: cosine to the viewer where their rim is at half strength.
static float rim_power_from(float facing) { return clampf(logf(0.5f) / logf(clampf(1 - facing, 0.02f, 0.97f)), 0.5f, 30); }

static void poiyomi(Import* im, const Props* p, AvMaterial* m, MatExtra* x) {
    base(im, p, m, "_MainTex", "_Color");
    int mode = whole(p, "_Mode", 0); // 0 opaque, 1 cutout, 9 blended with a cut, the rest blend
    m->alpha_mode = mode == 0 ? AV_OPAQUE : mode == 1 ? AV_CUTOUT : AV_BLEND;
    m->cutoff = num(p, "_Cutoff", 0.5f);
    m->cull = cull(p, "_Cull");
    m->zwrite = num(p, "_ZWrite", 1) > 0.5f;
    m->tex_normal = tex(im, p, "_BumpMap");
    vec3 tint = rgb(m->base_color);
    int shading = num(p, "_ShadingEnabled", 1) > 0.5f ? whole(p, "_LightingMode", 5) : 5;
    m->shade_color = tint;
    switch (shading) {
    case 1: // layered shadow, the same model as lilToon's
        m->shade_border = num(p, "_ShadowBorder", 0.5f);
        m->shade_softness = num(p, "_ShadowBlur", 0.1f);
        m->shade_strength = num(p, "_ShadowStrength", 1);
        m->shade_color = v3_scale(tint, rgb(color(p, "_ShadowColor", WHITE)));
        break;
    case 4: // two painted shades; the first one carries the look
        m->shade_border = num(p, "_BaseColor_Step", 0.5f);
        m->shade_softness = num(p, "_BaseShade_Feather", 0.0001f);
        m->shade_strength = 1;
        m->shade_color = rgb(color(p, "_1st_ShadeColor", WHITE));
        m->tex_shade = tex(im, p, "_1st_ShadeMap");
        break;
    case 2: { // wrapped
        float a = num(p, "_LightingGradientStart", 0), b = num(p, "_LightingGradientEnd", 0.5f);
        m->shade_border = (a + b) * 0.5f;
        m->shade_softness = fabsf(b - a);
        m->shade_strength = num(p, "_ShadowStrength", 1);
        m->shade_color = v3_scale(tint, rgb(color(p, "_LightingShadowColor", WHITE)));
        break;
    }
    case 5: m->shade_strength = 0; break; // flat: takes the light's colour but has no shadow side
    default: // a ramp picture (0), skin, realistic, cloth, face map: a plain shadow side at the same place
        m->shade_border = clamp01(0.5f + (shading == 0 ? num(p, "_ShadowOffset", 0) : 0.1f));
        m->shade_softness = shading == 0 ? 0.15f : 0.5f;
        m->shade_strength = num(p, "_ShadowStrength", 1);
        m->shade_color = v3_mul(tint, shading == 0 ? 0.45f : 0.3f);
        log_line("material %s: Poiyomi shading mode %d is drawn as a plain two-tone shadow", m->name, shading);
    }
    if (on(p, "_EnableEmission")) {
        emission(im, p, m, "_EmissionMap", num(p, "_EmissionStrength", 0));
        if (on(p, "_EmissionBaseColorAsMap")) { m->emission = v3_scale(m->emission, tint); if (m->tex_emission < 0) m->tex_emission = m->tex_base; }
    }
    if (on(p, "_EnableRimLighting")) {
        float power = maxf(num(p, "_RimPower", 1), 0.05f);
        if (num(p, "_RimStyle", 0) == 2) { // lilToon's rim
            float border = clampf(num(p, "_RimBorder", 0.5f), 0.02f, 0.98f), fresnel = num(p, "_RimFresnelPower", 3.5f);
            m->rim_color = rgb(color(p, "_RimColor", WHITE));
            m->rim_power = clampf(fresnel * logf(0.5f) / logf(border), 0.3f, 30);
            m->rim_strength = color(p, "_RimColor", WHITE).w;
            x->rim_base_mix = num(p, "_RimMainStrength", 0);
        } else {
            float width = clamp01(num(p, "_RimWidth", 0.8f)), inner = has(p, "_RimSharpness") ? minf(num(p, "_RimSharpness", 0.25f), width) : width * (1 - clamp01(num(p, "_RimBlur", 0.65f)));
            m->rim_color = rgb(color(p, "_RimLightColor", WHITE));
            m->rim_power = rim_power_from(powf((inner + width) * 0.5f, 1 / power));
            m->rim_strength = num(p, "_RimBlendStrength", 1) + num(p, "_RimStrength", 0);
            x->rim_base_mix = num(p, "_RimBaseColorMix", 0);
            x->rim_replace = num(p, "_RimPoiBlendMode", 0) == 0;
        }
    }
    if (on(p, "_MatcapEnable") && (m->tex_matcap = tex_sphere(im, p, "_Matcap")) >= 0) {
        float k = num(p, "_MatcapIntensity", 1) * lum(rgb(color(p, "_MatcapColor", WHITE)));
        m->matcap_strength = k * (num(p, "_MatcapAdd", 0) + num(p, "_MatcapScreen", 0) + 0.5f * num(p, "_MatcapReplace", 0));
        x->matcap_base_mix = k * num(p, "_MatcapMixed", 0); // adds base * sphere map
        if (num(p, "_MatcapMultiply", 0) > 0) log_line("material %s: its multiplied matcap is left out", m->name);
    }
    if (on(p, "_EnableOutlines")) {
        m->outline_width = num(p, "_LineWidth", 0) * 0.01f; // centimetres
        m->outline_color = color(p, "_LineColor", WHITE);
        if (texture_id(p, "_OutlineMask")) log_line("material %s: the mask of its outline is not used, the line is drawn everywhere", m->name);
    }
}

static void liltoon(Import* im, const Props* p, AvMaterial* m, MatExtra* x) {
    base(im, p, m, "_MainTex", "_Color");
    vec3 tint = rgb(m->base_color);
    int multi = whole(p, "_TransparentMode", 0);
    m->alpha_mode = str_ifind(p->shader, "cutout") || multi == 1 ? AV_CUTOUT : str_ifind(p->shader, "trans") || multi >= 2 ? AV_BLEND : AV_OPAQUE;
    m->cutoff = num(p, "_Cutoff", 0.5f);
    m->cull = cull(p, "_Cull");
    m->zwrite = num(p, "_ZWrite", 1) > 0.5f;
    if (on(p, "_UseBumpMap")) m->tex_normal = tex(im, p, "_BumpMap");
    m->unlit = num(p, "_AsUnlit", 0) > 0.5f;
    m->shade_color = tint;
    m->shade_strength = 0;
    if (on(p, "_UseShadow")) {
        m->shade_border = num(p, "_ShadowBorder", 0.5f);
        m->shade_softness = num(p, "_ShadowBlur", 0.1f);
        m->shade_strength = num(p, "_ShadowStrength", 1);
        m->shade_color = v3_scale(tint, rgb(color(p, "_ShadowColor", WHITE)));
        m->tex_shade = tex(im, p, "_ShadowColorTex");
    }
    if (on(p, "_UseEmission")) emission(im, p, m, "_EmissionMap", num(p, "_EmissionBlend", 1) * color(p, "_EmissionColor", WHITE).w);
    if (on(p, "_UseRim")) {
        vec4 c = color(p, "_RimColor", WHITE);
        float border = clampf(num(p, "_RimBorder", 0.5f), 0.02f, 0.98f), fresnel = num(p, "_RimFresnelPower", 3.5f);
        m->rim_color = rgb(c);
        m->rim_power = clampf(fresnel * logf(0.5f) / logf(border), 0.3f, 30);
        m->rim_strength = c.w;
        x->rim_base_mix = num(p, "_RimMainStrength", 0);
    }
    if (on(p, "_UseMatCap") && (m->tex_matcap = tex_sphere(im, p, "_MatCapTex")) >= 0) {
        vec4 c = color(p, "_MatCapColor", WHITE);
        float k = num(p, "_MatCapBlend", 1) * c.w * lum(rgb(c));
        int how = whole(p, "_MatCapBlendMode", 1); // 0 replaces, 1 adds, 2 screens, 3 multiplies
        m->matcap_strength = how == 3 ? 0 : how == 0 ? 0.5f * k : k;
        if (how == 3) log_line("material %s: its multiplied matcap is left out", m->name);
    }
    if (str_ifind(p->shader, "outline") || (str_ifind(p->shader, "multi") && on(p, "_UseOutline"))) {
        m->outline_width = num(p, "_OutlineWidth", 0.08f) * 0.01f;
        m->outline_color = color(p, "_OutlineColor", WHITE);
        if (texture_id(p, "_OutlineWidthMask")) log_line("material %s: the mask of its outline is not used, the line is drawn everywhere", m->name);
    }
}

static void mtoon(Import* im, const Props* p, AvMaterial* m) {
    bool v1 = str_ifind(p->shader, "MToon10") != NULL;
    base(im, p, m, "_MainTex", "_Color");
    m->cutoff = num(p, "_Cutoff", 0.5f);
    m->shade_color = rgb(color(p, "_ShadeColor", WHITE));
    m->tex_shade = tex(im, p, v1 ? "_ShadeTex" : "_ShadeTexture");
    m->tex_normal = tex(im, p, "_BumpMap");
    emission(im, p, m, "_EmissionMap", 1);
    float shift, toony;
    if (v1) {
        int mode = whole(p, "_AlphaMode", 0);
        m->alpha_mode = mode == 0 ? AV_OPAQUE : mode == 1 ? AV_CUTOUT : AV_BLEND;
        m->zwrite = mode < 2 || on(p, "_TransparentWithZWrite");
        m->cull = on(p, "_DoubleSided") ? AV_CULL_NONE : AV_CULL_BACK;
        shift = num(p, "_ShadingShiftFactor", 0);
        toony = num(p, "_ShadingToonyFactor", 0.9f);
        m->shade_border = (1 - shift) * 0.5f; // lit from -shift -/+ (1 - toony) on the plain -1..1 scale
        m->shade_softness = maxf(1 - toony, 0);
    } else {
        int mode = whole(p, "_BlendMode", 0);
        m->alpha_mode = mode == 0 ? AV_OPAQUE : mode == 1 ? AV_CUTOUT : AV_BLEND;
        m->zwrite = num(p, "_ZWrite", mode != 2) > 0.5f;
        m->cull = cull(p, "_CullMode");
        shift = num(p, "_ShadeShift", 0);
        toony = num(p, "_ShadeToony", 0.9f);
        float hi = lerpf(1, shift, toony);
        m->shade_border = ((hi + shift) * 0.5f + 1) * 0.5f;
        m->shade_softness = maxf((hi - shift) * 0.5f, 0);
    }
    m->rim_color = rgb(color(p, "_RimColor", BLACK));
    m->rim_power = num(p, "_RimFresnelPower", v1 ? 5 : 1);
    m->rim_strength = lum(m->rim_color) > 0 ? 1.0f : 0;
    m->tex_matcap = tex_sphere(im, p, v1 ? "_MatcapTex" : "_SphereAdd");
    if (m->tex_matcap >= 0) m->matcap_strength = v1 ? lum(rgb(color(p, "_MatcapColor", WHITE))) : 1;
    int how = whole(p, "_OutlineWidthMode", 0); // 0 none, 1 in the world, 2 on the screen
    if (how) {
        m->outline_width = num(p, "_OutlineWidth", 0) * (v1 ? 1 : 0.01f) * (how == 2 ? 0.5f : 1);
        m->outline_color = color(p, "_OutlineColor", BLACK);
        if (texture_id(p, v1 ? "_OutlineWidthTex" : "_OutlineWidthTexture")) log_line("material %s: the mask of its outline is not used, the line is drawn everywhere", m->name);
    }
}

// Standard, URP Lit, Unlit, particles and anything unknown: by the property names most shaders share.
static void common(Import* im, const Props* p, AvMaterial* m, bool lit) {
    static const char* MAPS[] = {"_MainTex", "_BaseMap", "_BaseColorMap", "_BaseTex", "_Albedo", "_AlbedoMap", "_Diffuse", "_Texture"};
    static const char* COLORS[] = {"_Color", "_BaseColor", "_MainColor", "_TintColor"};
    const char *map = MAPS[0], *col = NULL;
    UVal v;
    for (int i = ARRAY_LEN(MAPS) - 1; i >= 0; i--) if (texture_id(p, MAPS[i])) map = MAPS[i];
    // URP keeps stale built-in values in _Color, so its own name goes first when that is its texture
    if (strcmp(map, "_BaseMap") == 0 && pair_find(&p->colors, "_BaseColor", &v)) col = "_BaseColor";
    for (int i = 0; i < ARRAY_LEN(COLORS) && !col; i++) if (pair_find(&p->colors, COLORS[i], &v)) col = COLORS[i];
    base(im, p, m, map, col ? col : "_Color");
    bool urp = has(p, "_Surface");
    int mode = whole(p, "_Mode", 0), q = p->queue >= 0 ? p->queue : m->render_order;
    if (urp) m->alpha_mode = on(p, "_Surface") ? AV_BLEND : on(p, "_AlphaClip") ? AV_CUTOUT : AV_OPAQUE;
    else if (has(p, "_Mode")) m->alpha_mode = mode == 0 ? AV_OPAQUE : mode == 1 ? AV_CUTOUT : AV_BLEND;
    else m->alpha_mode = keyword(p, "_ALPHABLEND_ON") || q > 2500 || str_ieq(p->type_tag, "Transparent") ? AV_BLEND
                       : keyword(p, "_ALPHATEST_ON") || q == 2450 || str_ieq(p->type_tag, "TransparentCutout") ? AV_CUTOUT : AV_OPAQUE;
    m->cutoff = num(p, "_Cutoff", 0.5f);
    m->cull = has(p, "_Cull") ? cull(p, "_Cull") : has(p, "_CullMode") ? cull(p, "_CullMode") : AV_CULL_BACK;
    m->zwrite = num(p, "_ZWrite", m->alpha_mode != AV_BLEND) > 0.5f;
    m->shade_color = v3_mul(rgb(m->base_color), 0.4f);
    m->shade_border = 0.6f;
    m->shade_softness = 0.5f;
    m->unlit = !lit;
    m->shade_strength = lit ? 1.0f : 0;
    if (lit) m->tex_normal = tex(im, p, "_BumpMap");
    if (keyword(p, "_EMISSION")) emission(im, p, m, "_EmissionMap", 1);
}

static int add_material(Import* im, const char* name) {
    Avatar* a = im->a;
    a->materials = (AvMaterial*)xrealloc(a->materials, sizeof(AvMaterial) * (size_t)(a->material_count + 1));
    im->extra = (MatExtra*)xrealloc(im->extra, sizeof(MatExtra) * (size_t)(a->material_count + 1));
    AvMaterial* m = &a->materials[a->material_count];
    memset(m, 0, sizeof *m);
    memset(&im->extra[a->material_count], 0, sizeof(MatExtra));
    str_copy(m->name, sizeof m->name, name);
    m->tex_base = m->tex_shade = m->tex_emission = m->tex_matcap = m->tex_normal = -1;
    m->base_color = WHITE;
    m->shade_color = v3(1, 1, 1);
    m->uv_st.x = m->uv_st.y = 1;
    m->cutoff = m->shade_border = 0.5f;
    m->shade_softness = 0.1f;
    m->shade_strength = m->rim_power = 1;
    m->outline_color = BLACK;
    m->render_order = 2000;
    m->zwrite = true;
    return a->material_count++;
}
static int queue_number(const char* tag) { // "Transparent+10"
    static const struct { const char* name; int q; } Q[] = {{"Background", 1000}, {"Geometry", 2000}, {"AlphaTest", 2450}, {"Transparent", 3000}, {"Overlay", 4000}};
    for (int i = 0; i < ARRAY_LEN(Q); i++) {
        size_t n = strlen(Q[i].name);
        char head[16] = "";
        str_copy(head, n + 1, tag);
        if (str_ieq(head, Q[i].name)) return Q[i].q + (int)clampf((float)atof(tag + (strlen(tag) > n ? n : strlen(tag))), -999, 999);
    }
    return -1;
}
int material_request(Import* im, int64_t id) {
    int at = u_index(im->file, id);
    if (at >= 0 && im->material_of[at] >= 0) return im->material_of[at];
    if (at < 0 || u_object(im->file, at)->class_id != UC_MATERIAL) {
        for (int i = 0; i < im->a->material_count; i++) if (!im->a->materials[i].source_shader[0]) return i;
        return add_material(im, "missing material");
    }
    UArena mem = {0};
    mem.limit = 256u << 20;
    UVal mat, sh, v;
    Props p;
    memset(&p, 0, sizeof p);
    u_parse(im->file, u_object(im->file, at), &mem, &mat);
    u_get(&mat, "m_SavedProperties.m_Floats", &p.floats);
    u_get(&mat, "m_SavedProperties.m_Ints", &p.ints);
    u_get(&mat, "m_SavedProperties.m_Colors", &p.colors);
    u_get(&mat, "m_SavedProperties.m_TexEnvs", &p.textures);
    if (!u_get(&mat, "m_ValidKeywords", &p.keywords)) u_get(&mat, "m_ShaderKeywords", &p.keywords);
    u_get(&mat, "m_InvalidKeywords", &p.loose_keywords);
    p.queue = (int)clampf((float)u_int(&mat, "m_CustomRenderQueue", -1), -1, 5000);
    const UObject* so = u_by_id(im->file, u_ref(&mat, "m_Shader"));
    if (so && so->class_id == UC_SHADER && u_parse(im->file, so, &mem, &sh)) {
        str_copy(p.shader, sizeof p.shader, u_str(&sh, "m_ParsedForm.m_Name"));
        u_get(&sh, "m_ParsedForm.m_PropInfo.m_Props", &p.defaults);
        u_get(&sh, "m_ParsedForm.m_SubShaders", &v);
        UVal sub = u_at(&v, 0), tags;
        u_get(&sub, "m_Tags.tags", &tags);
        for (int i = 0; i < u_len(&tags, NULL); i++) {
            UVal e = u_at(&tags, i);
            if (str_ieq(u_str(&e, "first"), "QUEUE")) str_copy(p.queue_tag, sizeof p.queue_tag, u_str(&e, "second"));
            if (str_ieq(u_str(&e, "first"), "RenderType")) str_copy(p.type_tag, sizeof p.type_tag, u_str(&e, "second"));
        }
    }
    if (pair_find(u_get(&mat, "stringTagMap", &v) ? &v : &p.floats, "RenderType", &sh) && sh.kind == U_STRING) str_copy(p.type_tag, sizeof p.type_tag, sh.v.s);

    int i = add_material(im, u_str(&mat, "m_Name"));
    im->material_of[at] = i;
    // texture_request never touches the materials, so these stay valid
    AvMaterial* m = &im->a->materials[i];
    MatExtra* x = &im->extra[i];
    str_copy(m->source_shader, sizeof m->source_shader, *p.shader ? p.shader : "unknown");
    int tagged = queue_number(p.queue_tag);
    if (tagged >= 0) m->render_order = tagged;
    if (str_ifind(p.shader, "poiyomi")) poiyomi(im, &p, m, x);
    else if (str_ifind(p.shader, "MToon")) mtoon(im, &p, m);
    else if (str_ifind(p.shader, "lilToon") || str_ifind(p.shader, "ltspass") || str_ifind(p.shader, "_lil")) liltoon(im, &p, m, x);
    else if (str_ifind(p.shader, "unlit") || str_ifind(p.shader, "particle")) common(im, &p, m, false);
    else {
        common(im, &p, m, true);
        if (!str_ifind(p.shader, "standard") && !str_ifind(p.shader, "lit")) log_line("material %s: shader \"%s\" is not known, its look is a guess", m->name, m->source_shader);
    }
    if (p.queue >= 0) m->render_order = p.queue;
    else if (tagged < 0) m->render_order = m->alpha_mode == AV_BLEND ? 3000 : m->alpha_mode == AV_CUTOUT ? 2450 : 2000;
    m->shade_border = clamp01(m->shade_border);
    m->shade_softness = clamp01(m->shade_softness);
    m->shade_strength = clamp01(m->shade_strength);
    m->outline_width = clampf(m->outline_width, 0, 0.1f);
    u_arena_free(&mem);
    return i;
}

// Rims and sphere maps that are mixed with the surface colour: the app only adds, so the average colour stands in.
void materials_finish(Import* im) {
    for (int i = 0; i < im->a->material_count; i++) {
        AvMaterial* m = &im->a->materials[i];
        const MatExtra* x = &im->extra[i];
        vec3 avg = m->tex_base >= 0 ? texture_average(&im->a->textures[m->tex_base]) : v3(1, 1, 1);
        avg = v3_scale(avg, rgb(m->base_color));
        vec3 c = v3_scale(m->rim_color, v3(lerpf(1, avg.x, x->rim_base_mix), lerpf(1, avg.y, x->rim_base_mix), lerpf(1, avg.z, x->rim_base_mix)));
        if (x->rim_replace > 0) c = v3(maxf(c.x - avg.x, 0), maxf(c.y - avg.y, 0), maxf(c.z - avg.z, 0)); // towards the rim colour instead of on top
        m->rim_color = c;
        if (lum(c) <= 0) m->rim_strength = 0;
        m->matcap_strength += x->matcap_base_mix * lum(avg);
    }
}
