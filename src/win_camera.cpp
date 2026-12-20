// win_camera.cpp - cameras through DirectShow. It is old, but it is the one interface that has everything: webcams,
// OBS Virtual Camera and drivers like the PS3 Eye's, none of which Media Foundation lists reliably.
#include <winsock2.h>
#include <windows.h>
#include <dshow.h>
#include <dvdmedia.h>
#include <qedit.h>
#include <new>
#include "capture.h"
#include "platform.h"
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

static const GUID CLSID_NullSink = {0xC1F400A4, 0x3F08, 0x11d3, {0x9F, 0x0B, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37}}; // CLSID_NullRenderer, which mingw lacks

template <class T> static void drop(T*& p) { if (p) { p->Release(); p = nullptr; } }
static DWORD fourcc(const GUID& g) { return g.Data1; }
static bool is_fourcc_guid(const GUID& g) { GUID b = MEDIASUBTYPE_YUY2; b.Data1 = g.Data1; return IsEqualGUID(b, g); }
#define FCC(a, b, c, d) ((DWORD)(a) | ((DWORD)(b) << 8) | ((DWORD)(c) << 16) | ((DWORD)(d) << 24))

static void to_utf8(char* out, size_t cap, const wchar_t* w) {
    if (!w || !WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, nullptr, nullptr)) out[0] = 0;
    out[cap - 1] = 0;
}
static void free_type(AM_MEDIA_TYPE* t) {
    if (t->cbFormat) CoTaskMemFree(t->pbFormat);
    if (t->pUnk) t->pUnk->Release();
    memset(t, 0, sizeof *t);
}
static void delete_type(AM_MEDIA_TYPE* t) { if (t) { free_type(t); CoTaskMemFree(t); } }

// calls fn for every video device until it returns true
template <class F> static void each_device(F fn) {
    ICreateDevEnum* de = nullptr;
    IEnumMoniker* em = nullptr;
    if (FAILED(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER, IID_ICreateDevEnum, (void**)&de))) return;
    if (de->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &em, 0) == S_OK) {
        IMoniker* m = nullptr;
        bool stop = false;
        while (!stop && em->Next(1, &m, nullptr) == S_OK) {
            CamDevice d;
            memset(&d, 0, sizeof d);
            IPropertyBag* bag = nullptr;
            if (SUCCEEDED(m->BindToStorage(nullptr, nullptr, IID_IPropertyBag, (void**)&bag))) {
                VARIANT v;
                VariantInit(&v);
                v.vt = VT_BSTR;
                if (SUCCEEDED(bag->Read(L"FriendlyName", &v, nullptr))) { to_utf8(d.name, sizeof d.name, v.bstrVal); VariantClear(&v); }
                bag->Release();
            }
            LPOLESTR id = nullptr;
            if (SUCCEEDED(m->GetDisplayName(nullptr, nullptr, &id))) { to_utf8(d.id, sizeof d.id, id); CoTaskMemFree(id); }
            if (d.name[0]) stop = fn(d, m);
            m->Release();
        }
        em->Release();
    }
    de->Release();
}
static void com_ready() { // per thread, never undone: the tracking thread lives as long as the program
    static thread_local bool done;
    if (!done) { CoInitializeEx(nullptr, COINIT_MULTITHREADED); done = true; }
}
int cam_list(CamDevice* out, int cap) {
    com_ready();
    int n = 0;
    each_device([&](const CamDevice& d, IMoniker*) { if (n < cap) out[n++] = d; return n >= cap; });
    return n;
}

struct Camera;
struct Grabber : ISampleGrabberCB { // lives inside Camera, so it is not reference counted
    Camera* cam;
    STDMETHODIMP QueryInterface(REFIID id, void** p) {
        if (IsEqualGUID(id, IID_IUnknown) || IsEqualGUID(id, IID_ISampleGrabberCB)) { *p = this; return S_OK; }
        *p = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return 2; }
    STDMETHODIMP_(ULONG) Release() { return 1; }
    STDMETHODIMP SampleCB(double, IMediaSample*) { return S_OK; }
    STDMETHODIMP BufferCB(double, BYTE* data, LONG size);
};
struct Camera {
    IGraphBuilder* graph; ICaptureGraphBuilder2* build; IBaseFilter *source, *grab_filter, *sink; ISampleGrabber* grab;
    IMediaControl* control; IMediaEvent* events;
    Grabber cb;
    int w, h; DWORD kind; int bits; bool bottom_up; // kind: FOURCC, 0 = RGB
    SRWLOCK lock; HANDLE fresh;
    uint8_t *latest, *work; size_t cap, size, work_size; double time, work_time;
    uint8_t* bgra; int ow, oh, step;
};
STDMETHODIMP Grabber::BufferCB(double, BYTE* data, LONG size) { // the driver's thread: only copy, newest picture wins
    platform_thread_rank();
    double now = time_now();
    if (now - cam->time < 0.002) Sleep(8); // some drivers, the PS3 Eye's without a camera, send empty pictures as fast as they can
    AcquireSRWLockExclusive(&cam->lock);
    cam->size = (size_t)size < cam->cap ? (size_t)size : cam->cap;
    memcpy(cam->latest, data, cam->size);
    cam->time = time_now();
    ReleaseSRWLockExclusive(&cam->lock);
    SetEvent(cam->fresh);
    return S_OK;
}

static const BITMAPINFOHEADER* header_of(const AM_MEDIA_TYPE* t, LONGLONG* interval) {
    if (IsEqualGUID(t->formattype, FORMAT_VideoInfo) && t->cbFormat >= sizeof(VIDEOINFOHEADER)) { VIDEOINFOHEADER* v = (VIDEOINFOHEADER*)t->pbFormat; *interval = v->AvgTimePerFrame; return &v->bmiHeader; }
    if (IsEqualGUID(t->formattype, FORMAT_VideoInfo2) && t->cbFormat >= sizeof(VIDEOINFOHEADER2)) { VIDEOINFOHEADER2* v = (VIDEOINFOHEADER2*)t->pbFormat; *interval = v->AvgTimePerFrame; return &v->bmiHeader; }
    return nullptr;
}
static void set_interval(AM_MEDIA_TYPE* t, LONGLONG v) {
    if (IsEqualGUID(t->formattype, FORMAT_VideoInfo)) ((VIDEOINFOHEADER*)t->pbFormat)->AvgTimePerFrame = v;
    else ((VIDEOINFOHEADER2*)t->pbFormat)->AvgTimePerFrame = v;
}
// Which uncompressed layout we read ourselves; anything else (MJPG, H264) goes through Windows' own decoder to RGB.
static bool direct(const GUID& g) {
    if (!is_fourcc_guid(g)) return false;
    DWORD f = fourcc(g);
    return f == FCC('Y', 'U', 'Y', '2') || f == FCC('U', 'Y', 'V', 'Y') || f == FCC('N', 'V', '1', '2') || f == FCC('I', '4', '2', '0') || f == FCC('I', 'Y', 'U', 'V') || f == FCC('Y', 'V', '1', '2');
}
static AM_MEDIA_TYPE* choose(IAMStreamConfig* sc, int want_fps) {
    int n = 0, size = 0;
    if (FAILED(sc->GetNumberOfCapabilities(&n, &size)) || size > (int)sizeof(VIDEO_STREAM_CONFIG_CAPS)) return nullptr;
    AM_MEDIA_TYPE* best = nullptr;
    double best_score = -1e9;
    LONGLONG best_iv = 0;
    for (int i = 0; i < n; i++) {
        VIDEO_STREAM_CONFIG_CAPS caps;
        AM_MEDIA_TYPE* t = nullptr;
        if (sc->GetStreamCaps(i, &t, (BYTE*)&caps) != S_OK || !t) continue;
        LONGLONG iv = 0;
        const BITMAPINFOHEADER* b = header_of(t, &iv);
        if (!b || !b->biWidth) { delete_type(t); continue; }
        int w = b->biWidth, h = abs(b->biHeight);
        LONGLONG want = 10000000 / want_fps;
        if (caps.MinFrameInterval > 0 && caps.MaxFrameInterval >= caps.MinFrameInterval) iv = want < caps.MinFrameInterval ? caps.MinFrameInterval : want > caps.MaxFrameInterval ? caps.MaxFrameInterval : want;
        double fps = iv > 0 ? 1e7 / (double)iv : 30, s = 0;
        s -= fabs(log((double)h / 480.0)) * 10;                        // around 480 lines is plenty for a face
        if (h < 360) s -= 8;
        s -= fps < want_fps * 0.9 ? (want_fps - fps) * 1.0 : 0;         // too slow hurts most
        if (direct(t->subtype)) s += 3;
        else if (IsEqualGUID(t->subtype, MEDIASUBTYPE_RGB24) || IsEqualGUID(t->subtype, MEDIASUBTYPE_RGB32)) s += 2;
        else if (fourcc(t->subtype) != FCC('M', 'J', 'P', 'G')) s -= 15;
        if ((double)w / h < 1.2) s -= 4;
        if (s > best_score) { best_score = s; best_iv = iv; delete_type(best); best = t; } else delete_type(t);
    }
    if (best && best_iv > 0) set_interval(best, best_iv);
    return best;
}

// ---- pixels: picture in, small BGRA out. `step` skips pixels of large pictures; the face model only looks at 256x256.
static inline int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static void yuv_row(const uint8_t* y, const uint8_t* u, const uint8_t* v, int ystep, int cstep, int cshift, int n, uint8_t* d) {
    int i = 0;
#if defined(__SSE2__) || defined(_M_X64)
    const __m128i c16 = _mm_set1_epi16(16), c128 = _mm_set1_epi16(128), ky = _mm_set1_epi16(149), kru = _mm_set1_epi16(204), kgu = _mm_set1_epi16(50), kgv = _mm_set1_epi16(104), kbu = _mm_set1_epi16(258), alpha = _mm_set1_epi8(-1);
    for (; i + 8 <= n; i += 8, d += 32) { // BT.601 in 7 bit fixed point, eight pixels at a time
        short yy[8], uu[8], vv[8];
        for (int k = 0; k < 8; k++) { int x = i + k, c = (x >> cshift) * cstep; yy[k] = y[x * ystep]; uu[k] = u[c]; vv[k] = v[c]; }
        __m128i Y = _mm_mullo_epi16(_mm_max_epi16(_mm_sub_epi16(_mm_loadu_si128((__m128i*)yy), c16), _mm_setzero_si128()), ky);
        __m128i U = _mm_sub_epi16(_mm_loadu_si128((__m128i*)uu), c128), V = _mm_sub_epi16(_mm_loadu_si128((__m128i*)vv), c128);
        // Y*149 reaches 35611 and is treated as unsigned: halve everything first to stay inside 16 bits
        Y = _mm_srli_epi16(Y, 1);
        __m128i r = _mm_srai_epi16(_mm_add_epi16(Y, _mm_srai_epi16(_mm_mullo_epi16(V, kru), 1)), 6);
        __m128i g = _mm_srai_epi16(_mm_sub_epi16(Y, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(U, kgu), _mm_mullo_epi16(V, kgv)), 1)), 6);
        __m128i b = _mm_srai_epi16(_mm_adds_epi16(Y, _mm_srai_epi16(_mm_mullo_epi16(U, kbu), 1)), 6);
        __m128i R = _mm_packus_epi16(r, r), G = _mm_packus_epi16(g, g), B = _mm_packus_epi16(b, b);
        __m128i bg = _mm_unpacklo_epi8(B, G), ra = _mm_unpacklo_epi8(R, alpha);
        _mm_storeu_si128((__m128i*)d, _mm_unpacklo_epi16(bg, ra));
        _mm_storeu_si128((__m128i*)(d + 16), _mm_unpackhi_epi16(bg, ra));
    }
#endif
    for (; i < n; i++, d += 4) {
        int c = (i >> cshift) * cstep, Y = (y[i * ystep] - 16) * 298, U = u[c] - 128, V = v[c] - 128;
        d[0] = (uint8_t)clamp8((Y + 516 * U + 128) >> 8);
        d[1] = (uint8_t)clamp8((Y - 100 * U - 208 * V + 128) >> 8);
        d[2] = (uint8_t)clamp8((Y + 409 * V + 128) >> 8);
        d[3] = 255;
    }
}
static bool convert(Camera* c) {
    const uint8_t* s = c->work;
    size_t need;
    int st = c->step;
    switch (c->kind) {
    case FCC('Y', 'U', 'Y', '2'): case FCC('U', 'Y', 'V', 'Y'): {
        size_t pitch = (size_t)c->w * 2;
        if (c->work_size < pitch * (size_t)c->h) return false;
        int o = c->kind == FCC('U', 'Y', 'V', 'Y');
        for (int y = 0; y < c->oh; y++) {
            const uint8_t* r = s + pitch * (size_t)(y * st);
            // with a step of 1 two pixels share a chroma pair; with 2 each pixel has its own
            yuv_row(r + o, r + 1 - o, r + 3 - o, 2 * st, st == 1 ? 4 : 2 * st, st == 1 ? 1 : 0, c->ow, c->bgra + (size_t)(y * c->ow) * 4);
        }
        return true;
    }
    case FCC('N', 'V', '1', '2'): case FCC('I', '4', '2', '0'): case FCC('I', 'Y', 'U', 'V'): case FCC('Y', 'V', '1', '2'): {
        bool nv = c->kind == FCC('N', 'V', '1', '2'), yv = c->kind == FCC('Y', 'V', '1', '2');
        size_t luma = (size_t)c->w * (size_t)c->h;
        need = luma + luma / 2;
        if (c->work_size < need) return false;
        int cp = nv ? c->w : c->w / 2, e = nv ? 2 : 1;
        const uint8_t *a = s + luma, *b = nv ? a + 1 : a + luma / 4;
        if (yv) { const uint8_t* t = a; a = b; b = t; }
        for (int y = 0; y < c->oh; y++) {
            size_t cr = (size_t)(y * st / 2) * (size_t)cp;
            yuv_row(s + (size_t)(y * st) * (size_t)c->w, a + cr, b + cr, st, st == 1 ? e : e * st / 2, st == 1 ? 1 : 0, c->ow, c->bgra + (size_t)(y * c->ow) * 4);
        }
        return true;
    }
    default: {
        int bpp = c->bits / 8;
        size_t pitch = ((size_t)c->w * (size_t)bpp + 3) & ~(size_t)3;
        if (bpp < 3 || c->work_size < pitch * (size_t)c->h) return false;
        for (int y = 0; y < c->oh; y++) {
            int sy = y * st;
            const uint8_t* r = s + pitch * (size_t)(c->bottom_up ? c->h - 1 - sy : sy);
            uint8_t* d = c->bgra + (size_t)(y * c->ow) * 4;
            for (int x = 0; x < c->ow; x++, d += 4) { const uint8_t* p = r + x * st * bpp; d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; d[3] = 255; }
        }
        return true;
    }
    }
}

void cam_close(void* p) {
    Camera* c = (Camera*)p;
    if (!c) return;
    if (c->control) c->control->Stop();
    if (c->grab) c->grab->SetCallback(nullptr, 1);
    drop(c->control); drop(c->events); drop(c->grab); drop(c->grab_filter); drop(c->sink); drop(c->source); drop(c->build); drop(c->graph);
    if (c->fresh) CloseHandle(c->fresh);
    free(c->latest); free(c->work); free(c->bgra);
    free(c);
}
void* cam_open(const CamDevice* want, int fps, char* err, size_t err_cap, char* info, size_t info_cap) {
    com_ready();
    Camera* c = XNEW(Camera);
    new (&c->cb) Grabber();
    c->cb.cam = c;
    InitializeSRWLock(&c->lock);
    c->fresh = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    each_device([&](const CamDevice& d, IMoniker* m) { if (strcmp(d.id, want->id)) return false; m->BindToObject(nullptr, nullptr, IID_IBaseFilter, (void**)&c->source); return true; });
    HRESULT hr = S_OK;
    const char* where = "open it";
    AM_MEDIA_TYPE t;
    memset(&t, 0, sizeof t);
    if (!c->source) { str_format(err, err_cap, "%s could not be opened", want->name); cam_close(c); return nullptr; }
#define STEP(what, call) if (SUCCEEDED(hr)) { where = what; hr = (call); }
    STEP("start DirectShow", CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_IGraphBuilder, (void**)&c->graph));
    STEP("start DirectShow", CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER, IID_ICaptureGraphBuilder2, (void**)&c->build));
    STEP("read its pictures", CoCreateInstance(CLSID_SampleGrabber, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter, (void**)&c->grab_filter));
    STEP("read its pictures", CoCreateInstance(CLSID_NullSink, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter, (void**)&c->sink));
    STEP("read its pictures", c->grab_filter->QueryInterface(IID_ISampleGrabber, (void**)&c->grab));
    STEP("connect it", c->build->SetFiltergraph(c->graph));
    STEP("connect it", c->graph->AddFilter(c->source, L"camera"));
    STEP("connect it", c->graph->AddFilter(c->grab_filter, L"grabber"));
    STEP("connect it", c->graph->AddFilter(c->sink, L"sink"));
    bool raw = false;
    if (SUCCEEDED(hr)) {
        IAMStreamConfig* sc = nullptr;
        if (FAILED(c->build->FindInterface(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, c->source, IID_IAMStreamConfig, (void**)&sc)))
            c->build->FindInterface(nullptr, &MEDIATYPE_Video, c->source, IID_IAMStreamConfig, (void**)&sc);
        if (sc) {
            if (AM_MEDIA_TYPE* best = choose(sc, fps)) {
                if (SUCCEEDED(sc->SetFormat(best))) raw = direct(best->subtype);
                delete_type(best);
            } else { // no list of formats: see what it does by itself
                AM_MEDIA_TYPE* cur = nullptr;
                if (SUCCEEDED(sc->GetFormat(&cur)) && cur) { raw = direct(cur->subtype); delete_type(cur); }
            }
            sc->Release();
        }
    }
    for (int attempt = 0; attempt < 2; attempt++) { // the camera's own layout first, then whatever Windows can turn into RGB
        if (FAILED(hr) && attempt == 0) break;
        AM_MEDIA_TYPE g;
        memset(&g, 0, sizeof g);
        g.majortype = MEDIATYPE_Video;
        if (!(raw && attempt == 0)) g.subtype = MEDIASUBTYPE_RGB24;
        where = "connect it";
        hr = c->grab->SetMediaType(&g);
        if (SUCCEEDED(hr)) hr = c->build->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, c->source, c->grab_filter, c->sink);
        if (FAILED(hr)) hr = c->build->RenderStream(nullptr, &MEDIATYPE_Video, c->source, c->grab_filter, c->sink);
        if (SUCCEEDED(hr)) {
            free_type(&t);
            hr = c->grab->GetConnectedMediaType(&t);
            bool rgb = IsEqualGUID(t.subtype, MEDIASUBTYPE_RGB24) || IsEqualGUID(t.subtype, MEDIASUBTYPE_RGB32);
            if (SUCCEEDED(hr) && (direct(t.subtype) || rgb)) break;
            if (SUCCEEDED(hr)) hr = VFW_E_INVALIDMEDIATYPE;
        }
        if (attempt == 0) { // undo the connections and go through RGB
            IEnumFilters* ef = nullptr;
            IBaseFilter* f = nullptr;
            c->graph->RemoveFilter(c->grab_filter);
            c->graph->RemoveFilter(c->sink);
            while (SUCCEEDED(c->graph->EnumFilters(&ef)) && ef) { // decoders added on the way
                bool removed = false;
                while (!removed && ef->Next(1, &f, nullptr) == S_OK) { if (f != c->source) { c->graph->RemoveFilter(f); removed = true; } f->Release(); }
                ef->Release();
                ef = nullptr;
                if (!removed) break;
            }
            c->graph->AddFilter(c->grab_filter, L"grabber");
            c->graph->AddFilter(c->sink, L"sink");
        }
    }
    LONGLONG iv = 0;
    const BITMAPINFOHEADER* b = SUCCEEDED(hr) ? header_of(&t, &iv) : nullptr;
    if (b && b->biWidth > 0 && b->biWidth <= 8192 && abs(b->biHeight) <= 8192) {
        c->w = b->biWidth;
        c->h = abs(b->biHeight);
        c->bits = b->biBitCount;
        c->kind = direct(t.subtype) ? fourcc(t.subtype) : 0;
        if (IsEqualGUID(t.subtype, MEDIASUBTYPE_RGB24)) c->bits = 24;
        if (IsEqualGUID(t.subtype, MEDIASUBTYPE_RGB32)) c->bits = 32;
        c->bottom_up = b->biHeight > 0;
        c->step = c->h >= 1440 ? 4 : c->h >= 900 ? 2 : 1;
        c->ow = c->w / c->step;
        c->oh = c->h / c->step;
        c->cap = (size_t)c->w * (size_t)c->h * 4 + 4096;
        c->latest = (uint8_t*)xmalloc(c->cap);
        c->work = (uint8_t*)xmalloc(c->cap);
        c->bgra = (uint8_t*)xcalloc((size_t)c->ow * (size_t)c->oh + 16, 4);
        char name[8] = "RGB";
        if (c->kind) { memcpy(name, &c->kind, 4); name[4] = 0; }
        str_format(info, info_cap, "%s, %dx%d %.0f fps %s", want->name, c->w, c->h, iv > 0 ? 1e7 / (double)iv : 0.0, name);
    } else if (SUCCEEDED(hr)) hr = VFW_E_INVALIDMEDIATYPE;
    free_type(&t);
    STEP("start it", c->grab->SetBufferSamples(FALSE));
    STEP("start it", c->grab->SetCallback(&c->cb, 1));
    STEP("start it", c->graph->QueryInterface(IID_IMediaControl, (void**)&c->control));
    if (SUCCEEDED(hr)) {
        IMediaFilter* mf = nullptr; // no clock: deliver pictures the moment they exist
        if (SUCCEEDED(c->graph->QueryInterface(IID_IMediaFilter, (void**)&mf))) { mf->SetSyncSource(nullptr); mf->Release(); }
        c->graph->QueryInterface(IID_IMediaEvent, (void**)&c->events);
        hr = c->control->Run();
        where = "start it";
    }
    if (FAILED(hr)) {
        bool busy = hr == HRESULT_FROM_WIN32(ERROR_BUSY) || hr == HRESULT_FROM_WIN32(ERROR_NO_SYSTEM_RESOURCES) || hr == HRESULT_FROM_WIN32(ERROR_GEN_FAILURE) || hr == E_ACCESSDENIED;
        if (hr == E_ACCESSDENIED) str_format(err, err_cap, "Windows blocks %s. Allow it in Settings > Privacy > Camera > desktop apps", want->name);
        else if (busy) str_format(err, err_cap, "%s is in use by another program", want->name);
        else str_format(err, err_cap, "%s: could not %s (error %08lx). Is another program using it?", want->name, where, (unsigned long)hr);
        cam_close(c);
        return nullptr;
    }
    return c;
}
int cam_read(void* p, CamFrame* f, int timeout_ms) {
    Camera* c = (Camera*)p;
    if (c->events) {
        long code;
        LONG_PTR a, b;
        while (c->events->GetEvent(&code, &a, &b, 0) == S_OK) {
            c->events->FreeEventParams(code, a, b);
            if (code == EC_DEVICE_LOST || code == EC_ERRORABORT) return -1;
        }
    }
    if (WaitForSingleObject(c->fresh, (DWORD)timeout_ms) != WAIT_OBJECT_0) return 0;
    AcquireSRWLockExclusive(&c->lock);
    uint8_t* t = c->latest;
    c->latest = c->work;
    c->work = t;
    c->work_size = c->size;
    c->work_time = c->time;
    ReleaseSRWLockExclusive(&c->lock);
    if (!convert(c)) return 0;
    f->pixels = c->bgra;
    f->w = c->ow;
    f->h = c->oh;
    f->stride = c->ow * 4;
    f->bpp = 4;
    f->bgr = true;
    f->time = c->work_time;
    return 1;
}
