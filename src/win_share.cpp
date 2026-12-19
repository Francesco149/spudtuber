// win_share.cpp - a Spout sender (https://spout.zeal.co): a shared D3D11 texture whose handle other programs find through
// named shared memory. Written against the public description of the protocol; only what a sender needs.
#include <winsock2.h>
#include <windows.h>
#include <d3d11.h>
#include "platform.h"
#include "sokol/sokol_gfx.h"

struct Info { uint32_t handle, width, height, format, usage; wchar_t description[128]; uint32_t partner; }; // what receivers read, 280 bytes
static_assert(sizeof(Info) == 280, "Spout's shared texture info");
enum { NAME = 256 };

struct Shared { HANDLE map, mutex; char* view; size_t size; };
static bool open_shared(Shared* s, const char* name, size_t size) {
    char m[300];
    str_format(m, sizeof m, "%s_mutex", name);
    s->map = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, (DWORD)size, name);
    s->view = s->map ? (char*)MapViewOfFile(s->map, FILE_MAP_ALL_ACCESS, 0, 0, 0) : nullptr;
    s->mutex = CreateMutexA(nullptr, FALSE, m);
    MEMORY_BASIC_INFORMATION i;
    s->size = s->view && VirtualQuery(s->view, &i, sizeof i) ? i.RegionSize : 0; // somebody may have made it with another size
    return s->view && s->mutex && s->size >= size;
}
static void close_shared(Shared* s) {
    if (s->view) UnmapViewOfFile(s->view);
    if (s->map) CloseHandle(s->map);
    if (s->mutex) CloseHandle(s->mutex);
    memset(s, 0, sizeof *s);
}
static bool lock(HANDLE m, DWORD ms) { DWORD r = WaitForSingleObject(m, ms); return r == WAIT_OBJECT_0 || r == WAIT_ABANDONED; }

struct SharedOutput { char name[NAME]; ID3D11Texture2D* tex; Shared names, active, info; HANDLE access; int max_names; };

static void set_listed(SharedOutput* s, bool on) { // the list is names of 256 bytes, packed, ended by an empty one
    if (!lock(s->names.mutex, 200)) return;
    char* p = s->names.view;
    int n = 0, at = -1;
    while (n < s->max_names && p[n * NAME]) { if (!strncmp(p + n * NAME, s->name, NAME)) at = n; n++; }
    if (on && at < 0 && n < s->max_names) { memset(p + n * NAME, 0, NAME); str_copy(p + n * NAME, NAME, s->name); }
    if (!on && at >= 0) { memmove(p + at * NAME, p + (at + 1) * NAME, (size_t)(n - 1 - at) * NAME); memset(p + (n - 1) * NAME, 0, NAME); }
    ReleaseMutex(s->names.mutex);
    if (lock(s->active.mutex, 200)) {
        if (on) { memset(s->active.view, 0, NAME); str_copy(s->active.view, NAME, s->name); }
        else if (!strncmp(s->active.view, s->name, NAME)) { memset(s->active.view, 0, NAME); if (p[0]) str_copy(s->active.view, NAME, p); }
        ReleaseMutex(s->active.mutex);
    }
}
SharedOutput* shared_output_create(const char* name, int w, int h) {
    ID3D11Device* dev = (ID3D11Device*)sg_d3d11_device();
    SharedOutput* s = XNEW(SharedOutput);
    str_copy(s->name, sizeof s->name, name);
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = (UINT)w;
    d.Height = (UINT)h;
    d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    HANDLE handle = nullptr;
    IDXGIResource* res = nullptr;
    if (SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &s->tex)) && SUCCEEDED(s->tex->QueryInterface(__uuidof(IDXGIResource), (void**)&res))) { res->GetSharedHandle(&handle); res->Release(); }
    DWORD max = 64, size = sizeof max;
    RegGetValueA(HKEY_CURRENT_USER, "Software\\Leading Edge\\Spout", "MaxSenders", RRF_RT_REG_DWORD, nullptr, &max, &size);
    if (max < 10 || max > 1024) max = 64;
    char access[300];
    str_format(access, sizeof access, "%s_SpoutAccessMutex", name);
    if (!handle || !open_shared(&s->names, "SpoutSenderNames", NAME) || !open_shared(&s->active, "ActiveSenderName", NAME) || !open_shared(&s->info, name, sizeof(Info)) || !(s->access = CreateMutexA(nullptr, FALSE, access))) {
        shared_output_destroy(s);
        return nullptr;
    }
    if (s->names.size < max * NAME) { // created too small above when nobody else had it: make the full list
        close_shared(&s->names);
        if (!open_shared(&s->names, "SpoutSenderNames", max * NAME) && !open_shared(&s->names, "SpoutSenderNames", NAME)) { shared_output_destroy(s); return nullptr; }
    }
    s->max_names = (int)(s->names.size / NAME);
    Info info = {};
    info.handle = (uint32_t)(uintptr_t)handle;
    info.width = (uint32_t)w;
    info.height = (uint32_t)h;
    info.format = (uint32_t)d.Format;
    GetModuleFileNameW(nullptr, info.description, 127);
    if (lock(s->info.mutex, 200)) { memcpy(s->info.view, &info, sizeof info); ReleaseMutex(s->info.mutex); }
    set_listed(s, true);
    log_line("sharing %dx%d with Spout as %s", w, h, name);
    return s;
}
void shared_output_publish(SharedOutput* s, const void* native) {
    if (!s || !native || !lock(s->access, 5)) return; // a receiver is reading: skip this picture
    ID3D11DeviceContext* ctx = (ID3D11DeviceContext*)sg_d3d11_device_context();
    ctx->CopyResource(s->tex, (ID3D11Texture2D*)native);
    ctx->Flush();
    ReleaseMutex(s->access);
}
void shared_output_destroy(SharedOutput* s) {
    if (!s) return;
    if (s->max_names) set_listed(s, false);
    close_shared(&s->info);
    close_shared(&s->active);
    close_shared(&s->names);
    if (s->access) CloseHandle(s->access);
    if (s->tex) s->tex->Release();
    free(s);
}

// reading a render target back, for pictures
extern "C" bool gpu_read_texture(sg_image img, int w, int h, uint8_t* bgra) {
    ID3D11Device* dev = (ID3D11Device*)sg_d3d11_device();
    ID3D11DeviceContext* ctx = (ID3D11DeviceContext*)sg_d3d11_device_context();
    ID3D11Texture2D *src = (ID3D11Texture2D*)sg_d3d11_query_image_info(img).tex2d, *tmp = nullptr;
    D3D11_TEXTURE2D_DESC d = {};
    if (!src) return false;
    src->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &tmp))) return false;
    ctx->CopyResource(tmp, src);
    bool ok = SUCCEEDED(ctx->Map(tmp, 0, D3D11_MAP_READ, 0, &m));
    if (ok) {
        for (int y = 0; y < h; y++) memcpy(bgra + (size_t)y * (size_t)w * 4, (uint8_t*)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
        ctx->Unmap(tmp, 0);
    }
    tmp->Release();
    return ok;
}
