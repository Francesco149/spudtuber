// busy.cpp - stands in for a heavy game: takes the keyboard focus and keeps every core busy, so that a --bench of spudtuber
// running beside it shows what is left for a program that is not in front.
//   zig c++ -target x86_64-windows-gnu -O2 tests/win/busy.cpp -luser32 -lgdi32 -ld3d11 -ldxgi -ld3dcompiler_47 -o build/win/busy.exe
//   busy SECONDS THREADS [beside | cover | minimise | behind] [gpu DRAWS LOOPS] [vram MB] [rank N] [high] [split]
// Where spudtuber's window is meanwhile (behind: it keeps the focus); a picture of DRAWS full-screen draws of LOOPS steps for
// each pixel, as fast as the graphics chip can (20 draws of 2000 are about 30 ms on a fast card); and so much of its memory in use.
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <string.h>
static volatile bool g_quit;
static int g_rank;
static bool g_split;
static DWORD WINAPI burn(void*) { SetThreadPriority(GetCurrentThread(), g_rank); volatile double x = 1; while (!g_quit) for (int i = 0; i < 10000; i++) x = x * 1.0000001 + 1e-9; return 0; }
static int g_drawn, g_draws = 1, g_loops = 4000, g_vram;
static DWORD WINAPI burn_gpu(void* window) { // a game that draws as fast as it can; its own busy threads must not hold it up
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    char code[600];
    snprintf(code, sizeof code, "float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0, 1); }"
                               "float4 ps(float4 p : SV_Position) : SV_Target { float a = p.x; [loop] for (int i = 0; i < %d; i++) a = sin(a * 1.01 + p.y); return a; }", g_loops);
    DXGI_SWAP_CHAIN_DESC d = {};
    d.BufferCount = 2; d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BufferDesc.Width = 1280; d.BufferDesc.Height = 720; d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.OutputWindow = (HWND)window; d.SampleDesc.Count = 1; d.Windowed = TRUE; d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain* sc; ID3D11Device* dev; ID3D11DeviceContext* ctx; ID3D11Texture2D* tex; ID3D11RenderTargetView* rt; ID3D11VertexShader* vs; ID3D11PixelShader* ps;
    ID3DBlob *v = nullptr, *p = nullptr;
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &sc, &dev, nullptr, &ctx))) return 1;
    if (FAILED(D3DCompile(code, strlen(code), nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &v, nullptr)) || FAILED(D3DCompile(code, strlen(code), nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &p, nullptr))) return 2;
    dev->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &vs);
    dev->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &ps);
    sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&tex);
    dev->CreateRenderTargetView(tex, nullptr, &rt);
    D3D11_VIEWPORT port = {0, 0, 1280, 720, 0, 1};
    static ID3D11RenderTargetView* hold[256]; // 64 MB each, cleared in turn so that Windows sees them used
    int held = 0;
    for (; held < g_vram / 64 && held < 256; held++) {
        D3D11_TEXTURE2D_DESC t = {4096, 4096, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        ID3D11Texture2D* x;
        if (FAILED(dev->CreateTexture2D(&t, nullptr, &x)) || FAILED(dev->CreateRenderTargetView(x, nullptr, &hold[held]))) break;
    }
    for (; !g_quit; g_drawn++) {
        ctx->OMSetRenderTargets(1, &rt, nullptr); ctx->RSSetViewports(1, &port); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs, nullptr, 0); ctx->PSSetShader(ps, nullptr, 0);
        for (int i = 0; i < g_draws; i++) { ctx->Draw(3, 0); if (g_split) ctx->Flush(); }
        const float grey[4] = {0.5f, 0.5f, 0.5f, 1};
        for (int i = 0; i < 8 && held; i++) ctx->ClearRenderTargetView(hold[(g_drawn * 8 + i) % held], grey);
        sc->Present(0, 0);
    }
    return 0;
}
static void front(HWND w) { // only the program in front may hand the focus on: a tap of Alt makes Windows believe we are
    for (int i = 0; i < 20 && GetForegroundWindow() != w; i++) {
        keybd_event(VK_MENU, 0, 0, 0); SetForegroundWindow(w); keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
        Sleep(50);
    }
}
static void pump() { MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m); }
int main(int argc, char** argv) {
    int seconds = argc > 1 ? atoi(argv[1]) : 10, threads = argc > 2 ? atoi(argv[2]) : 8;
    const char* how = argc > 3 ? argv[3] : "beside";
    if (seconds > 60) seconds = 60; // never a runaway
    if (threads > 64) threads = 64;
    bool draw = false;
    for (int i = 4; i < argc; i++) {
        if (!strcmp(argv[i], "gpu")) { draw = true; if (i + 2 < argc && atoi(argv[i + 1])) { g_draws = atoi(argv[i + 1]); g_loops = atoi(argv[i + 2]); } }
        if (!strcmp(argv[i], "rank") && i + 1 < argc) g_rank = atoi(argv[i + 1]); // of the busy threads: 2 highest, 15 time critical
        if (!strcmp(argv[i], "split")) g_split = true; // hand the draws over one by one, as games do: others get a chance in between
        if (!strcmp(argv[i], "high")) SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
        if (!strcmp(argv[i], "vram") && i + 1 < argc) { draw = true; g_vram = atoi(argv[i + 1]); }
    }
    HWND spud = nullptr;
    for (int i = 0; i < 100 && !(spud = FindWindowW(nullptr, L"Spudtuber")); i++) Sleep(50);
    if (!spud) { printf("no Spudtuber window\n"); return 1; }
    WNDCLASSW c = {};
    c.lpfnWndProc = DefWindowProcW; c.hInstance = GetModuleHandleW(nullptr); c.lpszClassName = L"spud-busy"; c.hbrBackground = (HBRUSH)GetStockObject(GRAY_BRUSH);
    RegisterClassW(&c);
    bool cover = !strcmp(how, "cover");
    HWND me = CreateWindowExW(0, c.lpszClassName, L"busy", (cover ? WS_POPUP : WS_OVERLAPPEDWINDOW) | WS_VISIBLE, 0, 0,
                              cover ? GetSystemMetrics(SM_CXSCREEN) : 300, cover ? GetSystemMetrics(SM_CYSCREEN) : 200, nullptr, nullptr, c.hInstance, nullptr);
    if (!strcmp(how, "minimise")) ShowWindow(spud, SW_SHOWMINNOACTIVE);
    front(!strcmp(how, "behind") ? spud : me);
    HANDLE t[64];
    for (int i = 0; i < threads; i++) t[i] = CreateThread(nullptr, 0, burn, nullptr, 0, nullptr);
    HANDLE gpu = draw ? CreateThread(nullptr, 0, burn_gpu, me, 0, nullptr) : nullptr;
    int mine = 0, n = 0;
    for (ULONGLONG end = GetTickCount64() + (ULONGLONG)seconds * 1000; GetTickCount64() < end; n++) { pump(); mine += GetForegroundWindow() == spud; Sleep(20); }
    DWORD pid = 0;
    GetWindowThreadProcessId(spud, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    printf("%s, %d threads: spudtuber in front %d%% of the time, minimised %d, priority class %lx\n", how, threads, mine * 100 / (n ? n : 1), IsIconic(spud) != 0, p ? GetPriorityClass(p) : 0);
    if (gpu) printf("gpu: %.0f pictures a second, %d draws of %d, %d MB held\n", (double)g_drawn / seconds, g_draws, g_loops, g_vram);
    g_quit = true;
    if (gpu) WaitForSingleObject(gpu, 2000);
    WaitForMultipleObjects((DWORD)threads, t, TRUE, 2000);
}
