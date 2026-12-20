#!/usr/bin/env python3
"""Re-applies our small changes to a fresh copy of third_party/sokol (run after updating it).

1. SG_PIXELFORMAT_BC1_SRGBA: Unity exports most colour textures as DXT1 sRGB; sokol only has linear BC1.
2. sokol_app accepts D3D feature level 10.0 and 10.1 GPUs (2007-2011 laptops). Our shaders are SM 4.0.
3. The graphics driver starts no helper threads of its own.
4. No extra sleep while minimised: the frame limit in main.c paces every frame, and OBS still shows the picture.
"""
import pathlib, re, sys
root = pathlib.Path(__file__).resolve().parent.parent / "third_party/sokol"
g = (root / "sokol_gfx.h").read_text()
if "BC1_SRGBA" not in g:
    def dup(pattern, repl):  # add a line after every line matching pattern
        global g
        g, n = re.subn(pattern, lambda m: m.group(0) + "\n" + m.expand(repl), g, flags=re.M)
        assert n, pattern
    dup(r"^    SG_PIXELFORMAT_BC1_RGBA,$", "    SG_PIXELFORMAT_BC1_SRGBA, // spudtuber")
    dup(r"^        case SG_PIXELFORMAT_BC1_RGBA:$", "        case SG_PIXELFORMAT_BC1_SRGBA:")
    dup(r"^        case SG_PIXELFORMAT_BC1_RGBA: +return GL_COMPRESSED.*$", "        case SG_PIXELFORMAT_BC1_SRGBA:          return 0x8C4D; // GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT")
    dup(r"^( +)_sg_pixelformat_sf\(&_sg\.formats\[SG_PIXELFORMAT_BC1_RGBA\]\);$", r"\1_sg_pixelformat_sf(&_sg.formats[SG_PIXELFORMAT_BC1_SRGBA]);")
    dup(r"^        case SG_PIXELFORMAT_BC1_RGBA: +return DXGI.*$", "        case SG_PIXELFORMAT_BC1_SRGBA:      return DXGI_FORMAT_BC1_UNORM_SRGB;")
    dup(r"^        case SG_PIXELFORMAT_BC1_RGBA: +return MTL.*$", "        case SG_PIXELFORMAT_BC1_SRGBA:              return MTLPixelFormatBC1_RGBA_sRGB;")
    dup(r"^        case SG_PIXELFORMAT_BC1_RGBA: +return WGPU.*$", "        case SG_PIXELFORMAT_BC1_SRGBA:      return WGPUTextureFormat_BC1RGBAUnormSrgb;")
    dup(r"^        case SG_PIXELFORMAT_BC1_RGBA: +return VK_.*$", "        case SG_PIXELFORMAT_BC1_SRGBA:      return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;")
if "spudtuber: D3D10.0" not in g:
    # the standard sample pattern needs feature level 10.1; below that only quality 0 exists
    g, n = re.subn(r"\(UINT\)D3D11_STANDARD_MULTISAMPLE_PATTERN|D3D11_STANDARD_MULTISAMPLE_PATTERN",
                   "(_sg_d3d11_GetFeatureLevel(_sg.d3d11.dev) >= D3D_FEATURE_LEVEL_10_1 ? (UINT)D3D11_STANDARD_MULTISAMPLE_PATTERN : 0) /* spudtuber: D3D10.0 */", g)
    assert n, "multisample pattern"
(root / "sokol_gfx.h").write_text(g)
a = (root / "sokol_app.h").read_text()
start = a.index("_SOKOL_PRIVATE HRESULT _sapp_d3d11_create_device(UINT extra_device_flags) {")
end = a.index("\n}\n", start) + 3
a = a[:start] + """_SOKOL_PRIVATE HRESULT _sapp_d3d11_create_device(UINT extra_device_flags) {
    // spudtuber: also accept D3D10-class GPUs, Windows 7 without the 11.1 runtime (it rejects the list with 11_1),
    // and fall back to the software rasteriser. SPUDTUBER_D3D=10 or =warp forces those paths for testing.
    // The driver draws on our thread: a busy program in front can keep its helper threads waiting for seconds, ours not.
    const UINT device_flags = D3D11_CREATE_DEVICE_SINGLETHREADED | D3D11_CREATE_DEVICE_BGRA_SUPPORT | extra_device_flags;
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    char mode[8] = {0};
    GetEnvironmentVariableA("SPUDTUBER_D3D", mode, sizeof(mode));
    D3D_FEATURE_LEVEL result;
    HRESULT hr = E_FAIL;
    for (int driver = mode[0] == 'w' ? 1 : 0; driver < 2 && FAILED(hr); driver++) {
        for (int first = mode[0] == '1' ? 3 : 0; first < 4 && FAILED(hr); first += first ? 4 : 1) {
            hr = D3D11CreateDevice(NULL, driver ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, NULL,
                                   device_flags | (driver ? 0 : D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS), levels + first, (UINT)(4 - first),
                                   D3D11_SDK_VERSION, &_sapp.d3d11.device, &result, &_sapp.d3d11.device_context);
        }
    }
    return hr;
}
""" + a[end:]
a, n = re.subn(r"    if \(!from_winproc\) \{\n        if \(IsIconic\(_sapp\.win32\.hwnd\)\) \{\n            Sleep\(.*\);\n        \}\n    \}\n",
               "    // spudtuber: no extra sleep while minimised\n", a)
assert n or "spudtuber: no extra sleep" in a, "sleep while minimised"
(root / "sokol_app.h").write_text(a)
print("sokol patched")
