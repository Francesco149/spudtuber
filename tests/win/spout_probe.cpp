// spout_probe.cpp - plays the receiver of a Spout sender: finds it by name, opens the shared texture, checks the picture
//   zig c++ -target x86_64-windows-gnu -O2 tests/win/spout_probe.cpp -ld3d11 -ldxgi -o build/win/spout_probe.exe
#include <windows.h>
#include <d3d11.h>
#include <stdio.h>
int main(int argc, char** argv) {
    const char* name = argc > 1 ? argv[1] : "Spudtuber";
    HANDLE list = OpenFileMappingA(FILE_MAP_READ, FALSE, "SpoutSenderNames"), act = OpenFileMappingA(FILE_MAP_READ, FALSE, "ActiveSenderName"), map = OpenFileMappingA(FILE_MAP_READ, FALSE, name);
    const char *l = list ? (const char*)MapViewOfFile(list, FILE_MAP_READ, 0, 0, 0) : nullptr, *a = act ? (const char*)MapViewOfFile(act, FILE_MAP_READ, 0, 0, 0) : nullptr;
    const unsigned* i = map ? (const unsigned*)MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0) : nullptr;
    printf("listed: %s, active: %s\n", l ? l : "-", a ? a : "-");
    if (!i) { printf("no sender\n"); return 1; }
    printf("handle %x size %ux%u format %u\n", i[0], i[1], i[2], i[3]);
    ID3D11Device* dev; ID3D11DeviceContext* ctx; ID3D11Texture2D *tex = nullptr, *cpu = nullptr;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return 2;
    HRESULT hr = S_OK;
    if (FAILED(hr = dev->OpenSharedResource((HANDLE)(ULONG_PTR)i[0], __uuidof(ID3D11Texture2D), (void**)&tex))) { printf("cannot open the texture: %lx\n", hr); return 3; }
    D3D11_TEXTURE2D_DESC d; tex->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    dev->CreateTexture2D(&d, nullptr, &cpu);
    unsigned last = 0; int changed = 0; size_t clear = 0, solid = 0, partial = 0, bad = 0;
    const int frames = argc > 2 ? atoi(argv[2]) : 30;
    for (int f = 0; f < frames; f++) {
        ctx->CopyResource(cpu, tex);
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(cpu, 0, D3D11_MAP_READ, 0, &m))) return 4;
        unsigned sum = 0; clear = solid = partial = bad = 0;
        for (UINT y = 0; y < d.Height; y++) { const unsigned char* p = (const unsigned char*)m.pData + y * m.RowPitch;
            for (UINT x = 0; x < d.Width; x++, p += 4) { sum = sum * 31 + p[0] + p[1] * 3 + p[2] * 7; if (p[3] == 0) clear++; else if (p[3] == 255) solid++; else partial++; if (p[0] > p[3] + 1 || p[1] > p[3] + 1 || p[2] > p[3] + 1) bad++; } }
        ctx->Unmap(cpu, 0);
        changed += f && sum != last; last = sum; Sleep(33);
    }
    printf("see-through %zu, solid %zu, edges %zu, not premultiplied %zu, frames that changed %d of %d\n", clear, solid, partial, bad, changed, frames - 1);
}
