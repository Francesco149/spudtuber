// busy.cpp - stands in for a heavy game: takes the keyboard focus and keeps every core busy, so that a --bench of spudtuber
// running beside it shows what is left for a program that is not in front.
//   zig c++ -target x86_64-windows-gnu -O2 tests/win/busy.cpp -luser32 -lgdi32 -ld3d11 -ldxgi -ld3dcompiler_47 -o build/win/busy.exe
//   busy SECONDS THREADS [beside | cover | minimise | behind] [gpu]    gpu: the graphics chip gets no rest either;  where spudtuber's window is meanwhile; behind: it keeps the focus
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <string.h>
static volatile bool g_quit;
static DWORD WINAPI burn(void*) { volatile double x = 1; while (!g_quit) for (int i = 0; i < 10000; i++) x = x * 1.0000001 + 1e-9; return 0; }
static int g_drawn;
static DWORD WINAPI burn_gpu(void* window) { // a game that draws as fast as it can, about 5 ms a picture on a fast card
    static const char code[] = "float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0, 1); }"
                               "float4 ps(float4 p : SV_Position) : SV_Target { float a = p.x; [loop] for (int i = 0; i < 4000; i++) a = sin(a * 1.01 + p.y); return a; }";
    DXGI_SWAP_CHAIN_DESC d = {};
    d.BufferCount = 2; d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BufferDesc.Width = 1280; d.BufferDesc.Height = 720; d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.OutputWindow = (HWND)window; d.SampleDesc.Count = 1; d.Windowed = TRUE; d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain* sc; ID3D11Device* dev; ID3D11DeviceContext* ctx; ID3D11Texture2D* tex; ID3D11RenderTargetView* rt; ID3D11VertexShader* vs; ID3D11PixelShader* ps;
    ID3DBlob *v = nullptr, *p = nullptr;
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &sc, &dev, nullptr, &ctx))) return 1;
    if (FAILED(D3DCompile(code, sizeof code - 1, nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &v, nullptr)) || FAILED(D3DCompile(code, sizeof code - 1, nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &p, nullptr))) return 2;
    dev->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &vs);
    dev->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &ps);
    sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&tex);
    dev->CreateRenderTargetView(tex, nullptr, &rt);
    D3D11_VIEWPORT port = {0, 0, 1280, 720, 0, 1};
    for (; !g_quit; g_drawn++) {
        ctx->OMSetRenderTargets(1, &rt, nullptr); ctx->RSSetViewports(1, &port); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs, nullptr, 0); ctx->PSSetShader(ps, nullptr, 0);
        ctx->Draw(3, 0);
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
    HANDLE gpu = argc > 4 && !strcmp(argv[4], "gpu") ? CreateThread(nullptr, 0, burn_gpu, me, 0, nullptr) : nullptr;
    int mine = 0, n = 0;
    for (ULONGLONG end = GetTickCount64() + (ULONGLONG)seconds * 1000; GetTickCount64() < end; n++) { pump(); mine += GetForegroundWindow() == spud; Sleep(20); }
    DWORD pid = 0;
    GetWindowThreadProcessId(spud, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    printf("%s, %d threads: spudtuber in front %d%% of the time, minimised %d, priority class %lx\n", how, threads, mine * 100 / (n ? n : 1), IsIconic(spud) != 0, p ? GetPriorityClass(p) : 0);
    if (gpu) printf("gpu: %.0f pictures a second\n", (double)g_drawn / seconds);
    g_quit = true;
    if (gpu) WaitForSingleObject(gpu, 2000);
    WaitForMultipleObjects((DWORD)threads, t, TRUE, 2000);
}
