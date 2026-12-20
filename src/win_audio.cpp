// win_audio.cpp - the microphone through WASAPI, shared mode
#include <winsock2.h>
#include <windows.h>
#include <initguid.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include "platform.h"
#include "thread.h"

static const GUID MY_FLOAT = {3, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}}; // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT

struct Mic {
    IMMDevice* dev; IAudioClient* client; IAudioCaptureClient* cap; WAVEFORMATEX* fmt; HANDLE ready;
    Thread thread; volatile bool quit, dead; bool is_float;
    MicCallback cb; void* user;
};
static void com_ready() { static thread_local bool done; if (!done) { CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); done = true; } }
static void device_name(IMMDevice* d, char* out, size_t cap) {
    out[0] = 0;
    IPropertyStore* ps = nullptr;
    if (FAILED(d->OpenPropertyStore(STGM_READ, &ps))) return;
    PROPVARIANT v;
    PropVariantInit(&v);
    if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) WideCharToMultiByte(CP_UTF8, 0, v.pwszVal, -1, out, (int)cap, nullptr, nullptr);
    out[cap - 1] = 0;
    PropVariantClear(&v);
    ps->Release();
}
template <class F> static void each_mic(F fn) {
    com_ready();
    IMMDeviceEnumerator* e = nullptr;
    IMMDeviceCollection* list = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&e))) return;
    if (SUCCEEDED(e->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &list))) {
        UINT n = 0;
        list->GetCount(&n);
        bool stop = false;
        for (UINT i = 0; i < n && !stop; i++) {
            IMMDevice* d = nullptr;
            if (FAILED(list->Item(i, &d))) continue;
            MicDevice m;
            memset(&m, 0, sizeof m);
            device_name(d, m.name, sizeof m.name);
            LPWSTR id = nullptr;
            if (SUCCEEDED(d->GetId(&id))) { WideCharToMultiByte(CP_UTF8, 0, id, -1, m.id, sizeof m.id - 1, nullptr, nullptr); CoTaskMemFree(id); }
            stop = fn(m, d);
            d->Release();
        }
        list->Release();
    }
    e->Release();
}
int mic_list(MicDevice* out, int cap) {
    int n = 0;
    each_mic([&](const MicDevice& m, IMMDevice*) { if (n < cap) out[n++] = m; return n >= cap; });
    return n;
}
static void mic_thread(void* arg) {
    Mic* m = (Mic*)arg;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    float mono[1024];
    int ch = m->fmt->nChannels, bytes = m->fmt->wBitsPerSample / 8;
    while (!m->quit) {
        platform_thread_rank();
        if (WaitForSingleObject(m->ready, 200) != WAIT_OBJECT_0) {
            UINT32 pad;
            if (m->client->GetCurrentPadding(&pad) == AUDCLNT_E_DEVICE_INVALIDATED) break;
            continue;
        }
        UINT32 packet = 0;
        HRESULT hr;
        while (SUCCEEDED(hr = m->cap->GetNextPacketSize(&packet)) && packet) {
            BYTE* data;
            UINT32 frames;
            DWORD flags;
            if (FAILED(hr = m->cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
            for (UINT32 at = 0; at < frames;) {
                int n = (int)(frames - at < 1024 ? frames - at : 1024);
                for (int i = 0; i < n; i++) {
                    float s = 0;
                    if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT))
                        for (int k = 0; k < ch; k++) {
                            const BYTE* p = data + ((size_t)(at + (UINT32)i) * (size_t)ch + (size_t)k) * (size_t)bytes;
                            if (m->is_float) { float f; memcpy(&f, p, 4); s += f; }
                            else if (bytes == 2) { int16_t v; memcpy(&v, p, 2); s += v / 32768.0f; }
                            else if (bytes == 3) s += (float)((int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) / 2147483648.0);
                            else if (bytes == 4) { int32_t v; memcpy(&v, p, 4); s += (float)(v / 2147483648.0); }
                        }
                    mono[i] = s / (float)ch;
                }
                m->cb(mono, n, (int)m->fmt->nSamplesPerSec, m->user);
                at += (UINT32)n;
            }
            m->cap->ReleaseBuffer(frames);
        }
        if (FAILED(hr)) break; // unplugged
    }
    m->dead = true;
    CoUninitialize();
}
void mic_close(void* p) {
    Mic* m = (Mic*)p;
    if (!m) return;
    m->quit = true;
    thread_join(&m->thread);
    if (m->client) m->client->Stop();
    if (m->cap) m->cap->Release();
    if (m->client) m->client->Release();
    if (m->dev) m->dev->Release();
    if (m->fmt) CoTaskMemFree(m->fmt);
    if (m->ready) CloseHandle(m->ready);
    free(m);
}
bool mic_alive(void* p) { return p && !((Mic*)p)->dead; }
void* mic_open(const char* name, MicCallback cb, void* user, char* err, size_t err_cap) {
    com_ready();
    Mic* m = XNEW(Mic);
    m->cb = cb;
    m->user = user;
    if (*name) {
        each_mic([&](const MicDevice& d, IMMDevice* dev) { if (!str_ieq(d.name, name) && strcmp(d.id, name)) return false; m->dev = dev; dev->AddRef(); return true; });
        if (!m->dev) { str_format(err, err_cap, "\"%s\" is not connected", name); mic_close(m); return nullptr; }
    } else {
        IMMDeviceEnumerator* e = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&e))) {
            if (FAILED(e->GetDefaultAudioEndpoint(eCapture, eCommunications, &m->dev))) e->GetDefaultAudioEndpoint(eCapture, eConsole, &m->dev);
            e->Release();
        }
        if (!m->dev) { str_format(err, err_cap, "No microphone found"); mic_close(m); return nullptr; }
    }
    HRESULT hr = m->dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&m->client);
    if (SUCCEEDED(hr)) hr = m->client->GetMixFormat(&m->fmt);
    if (SUCCEEDED(hr)) {
        m->is_float = m->fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                      (m->fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && m->fmt->cbSize >= 22 && IsEqualGUID(((WAVEFORMATEXTENSIBLE*)m->fmt)->SubFormat, MY_FLOAT));
        hr = m->client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 400000, 0, m->fmt, nullptr); // 40 ms
    }
    m->ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (SUCCEEDED(hr)) hr = m->client->SetEventHandle(m->ready);
    if (SUCCEEDED(hr)) hr = m->client->GetService(__uuidof(IAudioCaptureClient), (void**)&m->cap);
    if (SUCCEEDED(hr)) hr = m->client->Start();
    if (FAILED(hr) || !thread_start(&m->thread, mic_thread, m)) {
        if (hr == E_ACCESSDENIED) str_format(err, err_cap, "Windows blocks the microphone. Allow it in Settings > Privacy > Microphone > desktop apps");
        else if (hr == AUDCLNT_E_DEVICE_IN_USE) str_format(err, err_cap, "Another program uses this microphone alone");
        else str_format(err, err_cap, "The microphone did not start (error %08lx)", (unsigned long)hr);
        mic_close(m);
        return nullptr;
    }
    char n[128];
    device_name(m->dev, n, sizeof n);
    log_line("microphone: %s, %lu Hz", n, (unsigned long)m->fmt->nSamplesPerSec);
    return m;
}
