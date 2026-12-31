// Screen capture (Windows Graphics Capture, DXGI duplication fallback), GPU scaling to NV12 and
// Media Foundation encoding on one paced thread.
#include "core.h"
#include <dwmapi.h>
#include <inspectable.h>
#include <roapi.h>

#include <timeapi.h>
#include <winstring.h>

// Windows Graphics Capture ABI (only the members used here; layouts follow the Windows SDK IDL).
struct SizeI { INT32 w, h; };
#define IFACE(n, base, g) struct __declspec(uuid(g)) n : public base
struct IWgcSurface;
IFACE(IWgcItem, IInspectable, "79C3F95B-31F7-4EC2-A464-632EF5D30760") {
    virtual HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING *) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(SizeI *) = 0;
};
IFACE(IWgcItemInterop, IUnknown, "3628E81B-3CAC-4C60-B7F4-23CE0E0C3356") {
    virtual HRESULT STDMETHODCALLTYPE CreateForWindow(HWND, REFIID, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateForMonitor(HMONITOR, REFIID, void **) = 0;
};
IFACE(IWgcSession, IInspectable, "814E42A9-F70F-4AD7-939B-FDDCC6EB880D") { virtual HRESULT STDMETHODCALLTYPE StartCapture() = 0; };
IFACE(IWgcSession2, IInspectable, "2C39AE40-7D2E-5044-804E-8B6799D4CF9E") {
    virtual HRESULT STDMETHODCALLTYPE get_Cursor(boolean *) = 0; virtual HRESULT STDMETHODCALLTYPE put_Cursor(boolean) = 0;
};
IFACE(IWgcSession3, IInspectable, "F2CDD966-22AE-5EA1-9596-3A289344C3BE") {
    virtual HRESULT STDMETHODCALLTYPE get_Border(boolean *) = 0; virtual HRESULT STDMETHODCALLTYPE put_Border(boolean) = 0;
};
IFACE(IWgcSession5, IInspectable, "67C0EA62-1F85-5061-925A-239BE0AC09CB") {
    virtual HRESULT STDMETHODCALLTYPE get_MinInterval(INT64 *) = 0; virtual HRESULT STDMETHODCALLTYPE put_MinInterval(INT64) = 0;
};
IFACE(IWgcFrame, IInspectable, "FA50C623-38DA-4B32-ACF3-FA9734AD800E") {
    virtual HRESULT STDMETHODCALLTYPE get_Surface(IInspectable **) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Time(INT64 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ContentSize(SizeI *) = 0;
};
IFACE(IWgcPool, IInspectable, "24EB6D22-1975-422E-82E7-780DBD8DDF24") {
    virtual HRESULT STDMETHODCALLTYPE Recreate(IInspectable *, INT32, INT32, SizeI) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryGetNextFrame(IWgcFrame **) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameArrived(void *, INT64 *) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameArrived(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCaptureSession(IWgcItem *, IWgcSession **) = 0;
};
IFACE(IWgcPoolStatics2, IInspectable, "589B103F-6BBC-5DF5-A991-02E28B3B66D5") {
    virtual HRESULT STDMETHODCALLTYPE CreateFreeThreaded(IInspectable *, INT32, INT32, SizeI, IWgcPool **) = 0;
};
IFACE(IClosableX, IInspectable, "30D5A829-7FA4-4026-83BB-D75BAE4EA99E") { virtual HRESULT STDMETHODCALLTYPE Close() = 0; };
IFACE(IDxgiAccess, IUnknown, "A9B3D012-3DF2-4EE3-B8D1-8695F457D3C1") { virtual HRESULT STDMETHODCALLTYPE GetInterface(REFIID, void **) = 0; };
#define UUIDOF(n, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) __CRT_UUID_DECL(n, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7)
UUIDOF(IWgcItem, 0x79C3F95B, 0x31F7, 0x4EC2, 0xA4, 0x64, 0x63, 0x2E, 0xF5, 0xD3, 0x07, 0x60)
UUIDOF(IWgcItemInterop, 0x3628E81B, 0x3CAC, 0x4C60, 0xB7, 0xF4, 0x23, 0xCE, 0x0E, 0x0C, 0x33, 0x56)
UUIDOF(IWgcSession, 0x814E42A9, 0xF70F, 0x4AD7, 0x93, 0x9B, 0xFD, 0xDC, 0xC6, 0xEB, 0x88, 0x0D)
UUIDOF(IWgcSession2, 0x2C39AE40, 0x7D2E, 0x5044, 0x80, 0x4E, 0x8B, 0x67, 0x99, 0xD4, 0xCF, 0x9E)
UUIDOF(IWgcSession3, 0xF2CDD966, 0x22AE, 0x5EA1, 0x95, 0x96, 0x3A, 0x28, 0x93, 0x44, 0xC3, 0xBE)
UUIDOF(IWgcSession5, 0x67C0EA62, 0x1F85, 0x5061, 0x92, 0x5A, 0x23, 0x9B, 0xE0, 0xAC, 0x09, 0xCB)
UUIDOF(IWgcFrame, 0xFA50C623, 0x38DA, 0x4B32, 0xAC, 0xF3, 0xFA, 0x97, 0x34, 0xAD, 0x80, 0x0E)
UUIDOF(IWgcPool, 0x24EB6D22, 0x1975, 0x422E, 0x82, 0xE7, 0x78, 0x0D, 0xBD, 0x8D, 0xDF, 0x24)
UUIDOF(IWgcPoolStatics2, 0x589B103F, 0x6BBC, 0x5DF5, 0xA9, 0x91, 0x02, 0xE2, 0x8B, 0x3B, 0x66, 0xD5)
UUIDOF(IClosableX, 0x30D5A829, 0x7FA4, 0x4026, 0x83, 0xBB, 0xD7, 0x5B, 0xAE, 0x4E, 0xA9, 0x9E)
UUIDOF(IDxgiAccess, 0xA9B3D012, 0x3DF2, 0x4EE3, 0xB8, 0xD1, 0x86, 0x95, 0xF4, 0x57, 0xD3, 0xC1)
extern "C" HRESULT WINAPI CreateDirect3D11DeviceFromDXGIDevice(IDXGIDevice *, IInspectable **);

template <class T> static HRESULT factory(const wchar_t *cls, Com<T> &out) {
    HSTRING h; WindowsCreateString(cls, (UINT32)wcslen(cls), &h);
    HRESULT hr = RoGetActivationFactory(h, __uuidof(T), out.vput());
    WindowsDeleteString(h);
    return hr;
}
static void close_rt(IUnknown *u) { if (!u) return; Com<IClosableX> c; if (SUCCEEDED(u->QueryInterface(__uuidof(IClosableX), c.vput()))) c->Close(); }

// ---------------------------------------------------------------- sources
static std::string win_exe(HWND h) {
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return "";
    wchar_t b[MAX_PATH]; DWORD n = MAX_PATH; std::wstring r;
    if (QueryFullProcessImageNameW(p, 0, b, &n)) r.assign(b, n);
    CloseHandle(p);
    size_t s = r.find_last_of(L'\\');
    return utf8(s == std::wstring::npos ? r : r.substr(s + 1));
}
static std::string win_title(HWND h) { wchar_t b[256]; int n = GetWindowTextW(h, b, 256); return utf8(std::wstring(b, n)); }
static bool capturable(HWND h) {
    if (!IsWindowVisible(h) || GetAncestor(h, GA_ROOT) != h || GetWindowTextLengthW(h) == 0) return false;
    if (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return false;
    DWORD cloaked = 0; DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, 4);
    DWORD pid; GetWindowThreadProcessId(h, &pid);
    return !cloaked && (pid != GetCurrentProcessId() || cfg_copy().i("allow_self"));
}
struct Mon { HMONITOR h; std::string dev, name; int w, hgt, hz; bool primary; };
static std::vector<Mon> monitors() {
    std::vector<Mon> out;
    EnumDisplayMonitors(0, 0, [](HMONITOR m, HDC, LPRECT, LPARAM l) -> BOOL {
        MONITORINFOEXW mi; mi.cbSize = sizeof mi; GetMonitorInfoW(m, (MONITORINFO *)&mi);
        DEVMODEW dm{}; dm.dmSize = sizeof dm; EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm);
        auto &v = *(std::vector<Mon> *)l;
        v.push_back({m, utf8(mi.szDevice), "", (int)dm.dmPelsWidth, (int)dm.dmPelsHeight, (int)dm.dmDisplayFrequency, (mi.dwFlags & MONITORINFOF_PRIMARY) != 0});
        return TRUE; }, (LPARAM)&out);
    std::stable_sort(out.begin(), out.end(), [](const Mon &a, const Mon &b) { return a.primary > b.primary; });
    for (size_t i = 0; i < out.size(); i++) out[i].name = out[i].primary ? "Primary display" : fmt("Display %d", (int)i + 1);
    return out;
}
std::string list_sources_json() {
    std::string s = "[";
    for (auto &m : monitors()) s += fmt("%s{\"id\":\"monitor:%s\",\"name\":\"%s\",\"detail\":\"%d x %d, %d Hz\",\"window\":false}", s.size() > 1 ? "," : "", jesc(m.dev).c_str(), m.name.c_str(), m.w, m.hgt, m.hz);
    struct Ctx { std::string *s; int n; } c{&s, 0};
    EnumWindows([](HWND h, LPARAM l) -> BOOL {
        auto &c = *(Ctx *)l;
        if (!capturable(h) || c.n >= 40) return TRUE;
        std::string e = win_exe(h), t = win_title(h);
        if (e.empty()) return TRUE;
        c.n++;
        *c.s += fmt("%s{\"id\":\"window:%s\",\"name\":\"%s\",\"detail\":\"%s\",\"window\":true}", c.s->size() > 1 ? "," : "", jesc(e + "|" + t).c_str(), jesc(t).c_str(), jesc(e).c_str());
        return TRUE; }, (LPARAM)&c);
    return s + "]";
}
struct Target { HWND wnd = nullptr; HMONITOR mon = nullptr; std::string name; };
// Windows are remembered as "exe|title" so a restarted game is found again: exact title first, then exe.
static Target resolve(const std::string &src) {
    Target t;
    if (src.compare(0, 7, "window:") == 0) {
        std::string id = src.substr(7); size_t b = id.find('|');
        struct Ctx { std::string exe, title; HWND best = nullptr; bool exact = false; } c;
        c.exe = id.substr(0, b); c.title = b == std::string::npos ? "" : id.substr(b + 1);
        EnumWindows([](HWND h, LPARAM l) -> BOOL {
            auto &c = *(Ctx *)l;
            if (!capturable(h) || _stricmp(win_exe(h).c_str(), c.exe.c_str())) return TRUE;
            bool ex = win_title(h) == c.title;
            if (!c.best || (ex && !c.exact)) { c.best = h; c.exact = ex; }
            return TRUE; }, (LPARAM)&c);
        t.wnd = c.best; t.name = c.best ? win_title(c.best) : (c.title.empty() ? c.exe : c.title);
        return t;
    }
    auto m = monitors();
    for (auto &x : m) if (src == "monitor:" + x.dev) { t.mon = x.h; t.name = x.name; }
    if (!t.mon && !m.empty()) { t.mon = m[0].h; t.name = m[0].name; }
    return t;
}

// ---------------------------------------------------------------- capture
struct Capturer {
    Com<ID3D11Device> dev; Com<ID3D11DeviceContext> ctx;
    Com<IInspectable> rt_dev; Com<IWgcItem> item; Com<IWgcPool> pool; Com<IWgcSession> session; Com<IWgcFrame> held;
    Com<IDXGIOutputDuplication> dup; Com<ID3D11Texture2D> dup_copy;
    Com<ID3D11Texture2D> tex; SizeI size{0, 0}, pool_size{0, 0};
    Target target; std::string backend; int64_t last_ok = 0;

    ~Capturer() { stop(); }
    void stop() {
        held.reset(); tex.reset();
        close_rt(session); session.reset(); close_rt(pool); pool.reset(); item.reset(); dup.reset(); dup_copy.reset();
    }
    bool start(const Target &t, bool cursor, int fps, std::string &err) {
        target = t; last_ok = now100();
        HRESULT hr = start_wgc(cursor, fps);
        if (SUCCEEDED(hr)) { backend = "Windows Graphics Capture"; return true; }
        logf("WGC start failed 0x%08lx", hr);
        stop();
        if (t.mon) { HRESULT h2 = start_dup(); if (SUCCEEDED(h2)) { backend = "Desktop Duplication"; return true; } logf("duplication failed 0x%08lx", h2); hr = h2; }
        err = fmt("Windows refused to capture this source (0x%08lx).", hr);
        return false;
    }
    HRESULT start_wgc(bool cursor, int fps) {
        HRESULT hr;
        Com<IWgcItemInterop> io; Com<IWgcPoolStatics2> ps;
        if (FAILED(hr = factory(L"Windows.Graphics.Capture.GraphicsCaptureItem", io))) return hr;
        if (FAILED(hr = factory(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", ps))) return hr;
        hr = target.wnd ? io->CreateForWindow(target.wnd, __uuidof(IWgcItem), item.vput()) : io->CreateForMonitor(target.mon, __uuidof(IWgcItem), item.vput());
        if (FAILED(hr)) return hr;
        if (FAILED(hr = CreateDirect3D11DeviceFromDXGIDevice(dev.as<IDXGIDevice>(), rt_dev.put()))) return hr;
        item->get_Size(&pool_size);
        if (pool_size.w < 2 || pool_size.h < 2) return E_INVALIDARG;
        if (FAILED(hr = ps->CreateFreeThreaded(rt_dev, 87, 3, pool_size, pool.put()))) return hr;
        if (FAILED(hr = pool->CreateCaptureSession(item, session.put()))) return hr;
        if (auto s2 = session.as<IWgcSession2>()) s2->put_Cursor(cursor);
        if (auto s3 = session.as<IWgcSession3>()) s3->put_Border(FALSE);
        if (auto s5 = session.as<IWgcSession5>()) s5->put_MinInterval(TPS / (fps * 2));
        return session->StartCapture();
    }
    HRESULT start_dup() {
        Com<IDXGIAdapter> ad; dev.as<IDXGIDevice>()->GetAdapter(ad.put());
        Com<IDXGIOutput> o;
        for (UINT i = 0; ad->EnumOutputs(i, o.put()) == S_OK; i++) {
            DXGI_OUTPUT_DESC d; o->GetDesc(&d);
            if (d.Monitor != target.mon) continue;
            auto o1 = o.as<IDXGIOutput1>();
            return o1 ? o1->DuplicateOutput(dev, dup.put()) : E_NOINTERFACE;
        }
        return DXGI_ERROR_NOT_FOUND;
    }
    // Picks up the newest frame. Returns 1 fresh, 0 unchanged, -1 source lost.
    int poll() {
        if (dup) {
            DXGI_OUTDUPL_FRAME_INFO fi; Com<IDXGIResource> r;
            HRESULT hr = dup->AcquireNextFrame(0, &fi, r.put());
            if (hr == DXGI_ERROR_WAIT_TIMEOUT) return 0;
            if (FAILED(hr)) return -1;
            auto t = r.as<ID3D11Texture2D>(); D3D11_TEXTURE2D_DESC d; t->GetDesc(&d);
            D3D11_TEXTURE2D_DESC e{}; if (dup_copy) dup_copy->GetDesc(&e);
            if (e.Width != d.Width || e.Height != d.Height) {
                d.MiscFlags = 0; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; d.Usage = D3D11_USAGE_DEFAULT; d.CPUAccessFlags = 0;
                dev->CreateTexture2D(&d, 0, dup_copy.put());
            }
            if (dup_copy) ctx->CopyResource(dup_copy, t);
            dup->ReleaseFrame();
            tex = dup_copy; size = {(int)d.Width, (int)d.Height};
            return tex ? 1 : -1;
        }
        if (!pool) return -1;
        if (target.wnd && !IsWindow(target.wnd)) return -1;
        Com<IWgcFrame> f, best;
        while (pool->TryGetNextFrame(f.put()) == S_OK && f) { if (best) close_rt(best); best = f; }
        if (!best) return 0;
        SizeI cs; best->get_ContentSize(&cs);
        Com<IInspectable> sf; best->get_Surface(sf.put());
        Com<ID3D11Texture2D> t; auto ac = sf.as<IDxgiAccess>();
        if (ac) ac->GetInterface(__uuidof(ID3D11Texture2D), t.vput());
        if (!t) return 0;
        if (held) close_rt(held);
        held = best; tex = t;
        size = {std::min(cs.w, pool_size.w), std::min(cs.h, pool_size.h)};
        if (cs.w != pool_size.w || cs.h != pool_size.h) {
            if (cs.w > 1 && cs.h > 1) { // resolution changed: this frame is still valid, later ones use the new pool
                Com<ID3D11Texture2D> cp; D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); d.MiscFlags = 0;
                if (SUCCEEDED(dev->CreateTexture2D(&d, 0, cp.put()))) { ctx->CopyResource(cp, t); tex = cp; }
                close_rt(held); held.reset();
                pool_size = cs; pool->Recreate(rt_dev, 87, 3, cs);
            }
        }
        return 1;
    }
};

// ---------------------------------------------------------------- scaler (BGRA -> NV12 BT.709, letterboxed)
struct Scaler {
    Com<ID3D11VideoDevice> vd; Com<ID3D11VideoContext> vc; Com<ID3D11VideoProcessorEnumerator> en; Com<ID3D11VideoProcessor> vp;
    std::map<std::pair<void *, UINT>, Com<ID3D11VideoProcessorOutputView>> outs;
    int iw = 0, ih = 0, ow = 0, oh = 0;
    bool ensure(ID3D11Device *dev, ID3D11DeviceContext *ctx, int w, int h, int W, int H, int fps) {
        if (vp && w == iw && h == ih && W == ow && H == oh) return true;
        outs.clear(); vp.reset(); en.reset();
        dev->QueryInterface(__uuidof(ID3D11VideoDevice), vd.vput()); ctx->QueryInterface(__uuidof(ID3D11VideoContext), vc.vput());
        if (!vd || !vc) return false;
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC d{D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE, {(UINT)fps, 1}, (UINT)w, (UINT)h, {(UINT)fps, 1}, (UINT)W, (UINT)H, D3D11_VIDEO_USAGE_OPTIMAL_SPEED};
        if (FAILED(vd->CreateVideoProcessorEnumerator(&d, en.put())) || FAILED(vd->CreateVideoProcessor(en, 0, vp.put()))) return false;
        iw = w; ih = h; ow = W; oh = H;
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE in{}, out{};
        in.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255; // full-range RGB
        out.YCbCr_Matrix = 1; out.RGB_Range = 1; out.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        vc->VideoProcessorSetStreamColorSpace(vp, 0, &in); vc->VideoProcessorSetOutputColorSpace(vp, &out);
        vc->VideoProcessorSetStreamFrameFormat(vp, 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        vc->VideoProcessorSetStreamAutoProcessingMode(vp, 0, FALSE);
        RECT sr{0, 0, w, h}; vc->VideoProcessorSetStreamSourceRect(vp, 0, TRUE, &sr);
        double k = std::min((double)W / w, (double)H / h);
        int dw = std::min(W, ((int)(w * k + 1.5)) & ~1), dh = std::min(H, ((int)(h * k + 1.5)) & ~1);
        int x = ((W - dw) / 2) & ~1, y = ((H - dh) / 2) & ~1;
        RECT dr{x, y, x + dw, y + dh}, full{0, 0, W, H};
        vc->VideoProcessorSetStreamDestRect(vp, 0, TRUE, &dr); vc->VideoProcessorSetOutputTargetRect(vp, TRUE, &full);
        return true;
    }
    HRESULT run(ID3D11Texture2D *src, ID3D11Texture2D *dst, UINT slice) {
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC id{}; id.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        Com<ID3D11VideoProcessorInputView> iv;
        HRESULT hr = vd->CreateVideoProcessorInputView(src, en, &id, iv.put());
        if (FAILED(hr)) return hr;
        auto &ov = outs[{dst, slice}];
        if (!ov) {
            D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC od{}; D3D11_TEXTURE2D_DESC td; dst->GetDesc(&td);
            if (td.ArraySize > 1) { od.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2DARRAY; od.Texture2DArray.FirstArraySlice = slice; od.Texture2DArray.ArraySize = 1; }
            else od.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
            if (FAILED(hr = vd->CreateVideoProcessorOutputView(dst, en, &od, ov.put()))) return hr;
        }
        D3D11_VIDEO_PROCESSOR_STREAM s{}; s.Enable = TRUE; s.pInputSurface = iv;
        return vc->VideoProcessorBlt(vp, ov, 0, 1, &s);
    }
};

// ---------------------------------------------------------------- encoder
static GUID subtype(int c) { return c == C_HEVC ? MFVideoFormat_HEVC : c == C_AV1 ? MFVideoFormat_AV1 : MFVideoFormat_H264; }
static const char *codec_name(int c) { return c == C_HEVC ? "HEVC" : c == C_AV1 ? "AV1" : "H.264"; }
struct Cand { Com<IMFActivate> act; std::string name; int vendor; bool hw; }; // vendor is the PCI id
static std::vector<Cand> find_encoders(int codec, bool hw) {
    std::vector<Cand> out;
    MFT_REGISTER_TYPE_INFO in{MFMediaType_Video, MFVideoFormat_NV12}, o{MFMediaType_Video, subtype(codec)};
    IMFActivate **a = nullptr; UINT32 n = 0;
    if (FAILED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, (hw ? MFT_ENUM_FLAG_HARDWARE : MFT_ENUM_FLAG_SYNCMFT) | MFT_ENUM_FLAG_SORTANDFILTER, &in, &o, &a, &n))) return out;
    for (UINT32 i = 0; i < n; i++) {
        Cand c; c.act.p = a[i]; c.hw = hw; c.vendor = 0;
        wchar_t b[256]; UINT32 l = 0;
        if (SUCCEEDED(a[i]->GetString(MFT_FRIENDLY_NAME_Attribute, b, 256, &l))) c.name = utf8(std::wstring(b, l));
        if (SUCCEEDED(a[i]->GetString(MFT_ENUM_HARDWARE_VENDOR_ID_Attribute, b, 256, &l)) && l > 4) c.vendor = (int)wcstol(b + 4, 0, 16);
        if (hw && !c.vendor) c.vendor = c.name.find("NVIDIA") != std::string::npos ? 0x10DE : c.name.find("AMD") != std::string::npos ? 0x1002 : c.name.find("Intel") != std::string::npos ? 0x8086 : 0;
        out.push_back(c);
    }
    CoTaskMemFree(a);
    return out;
}
static const char *family(int v) { return v == 0x10DE ? "nvenc" : v == 0x1002 || v == 0x1022 ? "amf" : v == 0x8086 ? "qsv" : "other"; }
std::string list_encoders_json() {
    std::string s = "[";
    for (int c = 0; c < 3; c++) for (int hw = 1; hw >= 0; hw--) for (auto &e : find_encoders(c, hw))
        s += fmt("%s{\"name\":\"%s\",\"codec\":\"%s\",\"kind\":\"%s\",\"hardware\":%s}", s.size() > 1 ? "," : "", jesc(e.name).c_str(), c == 0 ? "h264" : c == 1 ? "hevc" : "av1", hw ? family(e.vendor) : "software", hw ? "true" : "false");
    return s + "]";
}

// AMD's encoder keeps about 8 MB each time it is set up, even after it is released, so one that ran fine is used again
// when capture restarts with the same settings (a game closing and opening, a pause, another source of the same size).
static struct Spare { std::string key; Com<IMFTransform> t; Com<IMFActivate> act; Com<ID3D11Device> dev; Com<IMFDXGIDeviceManager> mgr;
    void drop() { if (t) { t->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0); if (auto s = t.as<IMFShutdown>()) s->Shutdown(); } t.reset(); if (act) act->ShutdownObject(); act.reset(); mgr.reset(); dev.reset(); key.clear(); } } spare;

struct Encoder {
    Com<IMFActivate> act; Com<IMFTransform> t; Com<IMFMediaEventGenerator> ev; Com<ICodecAPI> api;
    std::string name; bool hw = false; int codec = 0, need = 0, w = 0, h = 0, fps = 0; Bytes seq;
    std::map<int64_t, int64_t> sent; int64_t lat = 0; bool lost = false;
    std::function<void(Packet)> sink;

    void opt32(const GUID &g, ULONG v) { if (!api) return; VARIANT x; VariantInit(&x); x.vt = VT_UI4; x.ulVal = v; HRESULT hr = api->SetValue(&g, &x); if (FAILED(hr)) logf("codec option %08lx refused 0x%08lx", g.Data1, hr); }
    void optb(const GUID &g, bool v) { if (!api) return; VARIANT x; VariantInit(&x); x.vt = VT_BOOL; x.boolVal = v ? VARIANT_TRUE : VARIANT_FALSE; api->SetValue(&g, &x); }

    HRESULT open(Cand &c, int cd, int W, int H, int F, int kbps, IMFDXGIDeviceManager *mgr) {
        close(); codec = cd; w = W; h = H; fps = F; hw = c.hw; name = c.name; act = c.act;
        HRESULT hr = c.act->ActivateObject(__uuidof(IMFTransform), t.vput());
        if (FAILED(hr)) return hr;
        if (hw) {
            Com<IMFAttributes> at; if (FAILED(hr = t->GetAttributes(at.put()))) return hr;
            at->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
            if (FAILED(hr = t->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)mgr))) return hr;
        }
        api = t.as<ICodecAPI>();
        opt32(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_PeakConstrainedVBR);
        opt32(CODECAPI_AVEncCommonMeanBitRate, kbps * 1000u); opt32(CODECAPI_AVEncCommonMaxBitRate, kbps * 1500u);
        opt32(CODECAPI_AVEncMPVGOPSize, F); opt32(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
        // Low-latency mode would serialize frames and cap throughput at 1/latency, so only the CPU encoder uses it.
        if (!hw) optb(CODECAPI_AVLowLatencyMode, true);
        if ((int64_t)W * H * F > 1920ll * 1080 * 90) opt32(CODECAPI_AVEncCommonQualityVsSpeed, 0); // favour speed at 1080p120 / 4K
        Com<IMFMediaType> o; MFCreateMediaType(o.put());
        o->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); o->SetGUID(MF_MT_SUBTYPE, subtype(cd));
        o->SetUINT32(MF_MT_AVG_BITRATE, kbps * 1000u); o->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(o, MF_MT_FRAME_SIZE, W, H); MFSetAttributeRatio(o, MF_MT_FRAME_RATE, F, 1); MFSetAttributeRatio(o, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (cd == C_H264) o->SetUINT32(MF_MT_MPEG2_PROFILE, 100);
        o->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235); o->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        o->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709); o->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        if (FAILED(hr = t->SetOutputType(0, o, 0))) return hr;
        Com<IMFMediaType> i; MFCreateMediaType(i.put()); o->CopyAllItems(i);
        i->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12); i->DeleteItem(MF_MT_AVG_BITRATE); i->DeleteItem(MF_MT_MPEG2_PROFILE);
        if (FAILED(hr = t->SetInputType(0, i, 0))) return hr;
        return begin();
    }
    HRESULT begin() {
        read_seq();
        if (hw) ev = t.as<IMFMediaEventGenerator>();
        t->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        return t->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    }
    HRESULT reuse(int cd, int W, int H, int F) {
        close(); codec = cd; w = W; h = H; fps = F; hw = true; t = spare.t; act = spare.act; api = t.as<ICodecAPI>(); spare.t.reset(); spare.act.reset();
        UINT32 l; WCHAR b[64]; if (SUCCEEDED(act->GetString(MFT_FRIENDLY_NAME_Attribute, b, 64, &l))) name = utf8(b);
        HRESULT hr = begin(); opt32(CODECAPI_AVEncVideoForceKeyFrame, 1); return hr;
    }
    // Stops without releasing. False when the encoder is in no state to be used again.
    bool keep(const std::string &key, ID3D11Device *dev, IMFDXGIDeviceManager *mgr) {
        if (!t || !hw || lost || !ev || FAILED(t->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0)) || FAILED(t->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0)) || FAILED(t->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0))) return false;
        Com<IMFMediaEvent> e; while (ev->GetEvent(MF_EVENT_FLAG_NO_WAIT, e.put()) == S_OK) {} // requests from before the stop
        spare.key = key; spare.t = t; spare.act = act; spare.dev = dev; spare.mgr = mgr; ev.reset(); api.reset(); t.reset(); act.reset(); return true;
    }
    void read_seq() {
        Com<IMFMediaType> o; UINT32 n = 0;
        if (SUCCEEDED(t->GetOutputCurrentType(0, o.put())) && SUCCEEDED(o->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &n)) && n) { seq.resize(n); o->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, seq.data(), n, 0); }
    }
    void close() { if (t && hw) { t->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0); if (auto s = t.as<IMFShutdown>()) s->Shutdown(); } ev.reset(); api.reset(); t.reset(); if (act) act->ShutdownObject(); act.reset(); need = 0; seq.clear(); sent.clear(); lost = false; }
    ~Encoder() { close(); }

    HRESULT pull() {
        MFT_OUTPUT_STREAM_INFO si{}; t->GetOutputStreamInfo(0, &si);
        MFT_OUTPUT_DATA_BUFFER b{}; Com<IMFSample> own; DWORD st = 0;
        if (!(si.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) {
            Com<IMFMediaBuffer> mb; MFCreateSample(own.put()); MFCreateMemoryBuffer(std::max<DWORD>(si.cbSize, w * h * 2), mb.put()); own->AddBuffer(mb); b.pSample = own;
        }
        HRESULT hr = t->ProcessOutput(0, 1, &b, &st);
        if (b.pEvents) b.pEvents->Release();
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            Com<IMFMediaType> o; if (SUCCEEDED(t->GetOutputAvailableType(0, 0, o.put()))) t->SetOutputType(0, o, 0);
            read_seq(); return S_OK;
        }
        if (FAILED(hr)) return hr;
        Com<IMFSample> s; if (own) s = own; else s.p = b.pSample;
        if (!s) return S_OK;
        Com<IMFMediaBuffer> mb; BYTE *p; DWORD n; LONGLONG pts = 0; UINT32 clean = 0;
        s->GetSampleTime(&pts); s->GetUINT32(MFSampleExtension_CleanPoint, &clean);
        if (FAILED(s->ConvertToContiguousBuffer(mb.put())) || FAILED(mb->Lock(&p, 0, &n))) return S_OK;
        Packet k = make_packet(p, n, pts, codec == C_AV1 ? clean != 0 : annexb_key(codec, p, n)); mb->Unlock();
        auto it = sent.find(pts);
        if (it != sent.end()) { lat = now100() - it->second; sent.erase(sent.begin(), std::next(it)); }
        if (seq.empty()) read_seq();
        sink(std::move(k));
        return S_OK;
    }
    void pump() {
        if (!hw) return;
        Com<IMFMediaEvent> e;
        while (ev && ev->GetEvent(MF_EVENT_FLAG_NO_WAIT, e.put()) == S_OK) {
            MediaEventType ty; e->GetType(&ty); HRESULT st = S_OK; e->GetStatus(&st);
            if (ty == METransformNeedInput) need++;
            else if (ty == METransformHaveOutput) { if (FAILED(pull())) lost = true; }
            else if (ty == MEError || FAILED(st)) { logf("encoder event error 0x%08lx", st); lost = true; }
        }
    }
    bool ready() { return !hw || need > 0; }
    HRESULT submit(IMFSample *s, int64_t pts) {
        sent[pts] = now100();
        HRESULT hr = t->ProcessInput(0, s, 0);
        if (hw) { if (SUCCEEDED(hr)) need--; return hr; }
        while (pull() == S_OK) {}
        return hr;
    }
};

// ---------------------------------------------------------------- pipeline
static Com<ID3D11Device> make_device(HMONITOR mon, int &vendor, std::string &gpu) {
    Com<IDXGIFactory1> f; CreateDXGIFactory1(__uuidof(IDXGIFactory1), f.vput());
    Com<IDXGIAdapter1> a, pick;
    for (UINT i = 0; !pick && f && f->EnumAdapters1(i, a.put()) == S_OK; i++) {
        Com<IDXGIOutput> o;
        for (UINT j = 0; a->EnumOutputs(j, o.put()) == S_OK; j++) { DXGI_OUTPUT_DESC d; o->GetDesc(&d); if (d.Monitor == mon) { pick = a; break; } }
    }
    if (!pick && f) f->EnumAdapters1(0, pick.put());
    if (pick) { DXGI_ADAPTER_DESC1 d; pick->GetDesc1(&d); vendor = d.VendorId; gpu = utf8(d.Description); }
    Com<ID3D11Device> dev;
    for (UINT fl : {(UINT)D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, (UINT)D3D11_CREATE_DEVICE_BGRA_SUPPORT}) {
        HRESULT hr = D3D11CreateDevice(pick, pick ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, 0, fl, 0, 0, D3D11_SDK_VERSION, dev.put(), 0, 0);
        if (SUCCEEDED(hr)) break;
    }
    if (dev) { if (auto mt = dev.as<ID3D11Multithread>()) mt->SetMultithreadProtected(TRUE); if (auto x = dev.as<IDXGIDevice>()) x->SetGPUThreadPriority(5); }
    return dev;
}

static bool wait_quit(int ms) { // interruptible sleep between retries
    for (int i = 0; i < ms / 50; i++) { if (G.quit || G.restart_video) return true; Sleep(50); }
    return G.quit;
}

static void session(Config c) {
    int fps = std::max(30, std::min(120, c.i("fps", 60)));
    Target tg = resolve(c.s("source"));
    if (!tg.wnd && !tg.mon) { set_message(ST_UNAVAILABLE, "Waiting for " + tg.name + " to open"); wait_quit(1000); return; }
    if (tg.wnd && IsIconic(tg.wnd)) { set_message(ST_UNAVAILABLE, tg.name + " is minimized"); wait_quit(500); return; }
    int vendor = 0; std::string gpu, err;
    HMONITOR mon = tg.wnd ? MonitorFromWindow(tg.wnd, MONITOR_DEFAULTTOPRIMARY) : tg.mon;
    G.cap_mon = mon; Com<ID3D11Device> dev = make_device(mon, vendor, gpu);
    LUID luid{}; if (auto x = dev ? dev.as<IDXGIDevice>() : Com<IDXGIDevice>()) { Com<IDXGIAdapter> a; DXGI_ADAPTER_DESC d; if (SUCCEEDED(x->GetAdapter(a.put())) && SUCCEEDED(a->GetDesc(&d))) luid = d.AdapterLuid; }
    const std::string card = fmt("%lx.%lx/", luid.HighPart, luid.LowPart); if (spare.dev && spare.key.compare(0, card.size(), card) == 0 && spare.dev->GetDeviceRemovedReason() == S_OK) dev = spare.dev;
    if (!dev) { set_message(ST_ERROR, "No Direct3D 11 video device is available."); wait_quit(3000); return; }
    Com<ID3D11DeviceContext> ctx; dev->GetImmediateContext(ctx.put());
    Capturer cap; cap.dev = dev; cap.ctx = ctx;
    if (!cap.start(tg, c.i("cursor", 1), fps, err)) { set_message(ST_UNAVAILABLE, err); wait_quit(2000); return; }
    int64_t t0 = now100();
    while (cap.poll() != 1) { // the first frame fixes the output size
        if (G.quit || G.restart_video) return;
        if (now100() - t0 > 3 * TPS) { set_message(ST_UNAVAILABLE, "The source is not producing frames yet"); wait_quit(1000); return; }
        Sleep(5);
    }
    int codec = c.s("codec", "h264") == "hevc" ? C_HEVC : c.s("codec") == "av1" ? C_AV1 : C_H264;
    int sw = cap.size.w, sh = cap.size.h, H = std::min(c.i("height", 1080), sh), W = (int)((double)sw * H / sh + 0.5);
    int maxw = codec == C_H264 ? 4096 : 7680;
    if (W > maxw) { H = (int)((double)H * maxw / W); W = maxw; }
    W = std::max(128, W & ~1); H = std::max(128, H & ~1);
    int kbps = std::max(500, c.i("kbps", 12000));

    UINT tok; Com<IMFDXGIDeviceManager> mgr;
    Encoder enc; std::string pref = c.s("encoder", "auto"); HRESULT hr = E_FAIL;
    const std::string key = card + fmt("%s/%d/%dx%d@%d/%d", pref.c_str(), codec, W, H, fps, kbps);
    if (spare.t && spare.key == key && dev == spare.dev) { mgr = spare.mgr; hr = enc.reuse(codec, W, H, fps); logf("encoder %s again: 0x%08lx", enc.name.c_str(), hr); }
    if (FAILED(hr)) { enc.close(); spare.drop(); mgr.reset(); MFCreateDXGIDeviceManager(&tok, mgr.put()); mgr->ResetDevice(dev, tok); }
    if (FAILED(hr) && pref != "software") {
        auto cs = find_encoders(codec, true);
        // The encoder must live on the adapter that owns the captured display; others cannot open its textures.
        std::stable_sort(cs.begin(), cs.end(), [&](const Cand &a, const Cand &b) { return (a.vendor == vendor) > (b.vendor == vendor); });
        for (auto &e : cs) {
            if (pref != "auto" && pref != family(e.vendor)) continue;
            hr = enc.open(e, codec, W, H, fps, kbps, mgr);
            logf("encoder %s %dx%d@%d: 0x%08lx", e.name.c_str(), W, H, fps, hr);
            if (SUCCEEDED(hr)) break;
        }
    }
    if (FAILED(hr) && codec == C_H264 && (int64_t)W * H * fps <= 1920ll * 1080 * 60 * 11 / 10)
        for (auto &e : find_encoders(codec, false)) { hr = enc.open(e, codec, W, H, fps, kbps, mgr); logf("software %s: 0x%08lx", e.name.c_str(), hr); if (SUCCEEDED(hr)) break; }
    if (FAILED(hr)) {
        set_message(ST_ERROR, fmt("No encoder on %s accepts %s at %dx%d, %d FPS. Lower the FPS or resolution, or pick another codec.", gpu.c_str(), codec_name(codec), W, H, fps));
        while (!wait_quit(1000)) {}
        return;
    }

    // Input surfaces: a D3D11 sample allocator for hardware, CPU copies for the software encoder.
    Com<IMFVideoSampleAllocatorEx> alloc; Com<ID3D11Texture2D> nv12, stage;
    if (enc.hw) {
        MFCreateVideoSampleAllocatorEx(__uuidof(IMFVideoSampleAllocatorEx), alloc.vput());
        Com<IMFMediaType> mt; MFCreateMediaType(mt.put()); mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        MFSetAttributeSize(mt, MF_MT_FRAME_SIZE, W, H); MFSetAttributeRatio(mt, MF_MT_FRAME_RATE, fps, 1); mt->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        hr = E_FAIL;
        for (UINT bind : {(UINT)(D3D11_BIND_RENDER_TARGET | D3D11_BIND_VIDEO_ENCODER), (UINT)(D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE), (UINT)D3D11_BIND_RENDER_TARGET}) {
            Com<IMFAttributes> at; MFCreateAttributes(at.put(), 2); at->SetUINT32(MF_SA_D3D11_BINDFLAGS, bind); at->SetUINT32(MF_SA_D3D11_USAGE, D3D11_USAGE_DEFAULT);
            alloc->SetDirectXManager(mgr);
            if (SUCCEEDED(hr = alloc->InitializeSampleAllocatorEx(6, 24, at, mt))) break;
        }
    } else {
        D3D11_TEXTURE2D_DESC d{}; d.Width = W; d.Height = H; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_NV12; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET;
        hr = dev->CreateTexture2D(&d, 0, nv12.put());
        d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (SUCCEEDED(hr)) hr = dev->CreateTexture2D(&d, 0, stage.put());
    }
    if (FAILED(hr)) { set_message(ST_ERROR, fmt("Could not allocate video surfaces (0x%08lx).", hr)); wait_quit(3000); return; }

    {
        std::lock_guard<std::mutex> l(G.mu);
        int64_t keep = (int64_t)c.i("seconds", 60) * TPS;
        G.ring.clear(); G.ring.keep = keep + TPS; G.ring.st = spool((uint64_t)kbps * 1500 / 8 * (c.i("seconds", 60) + 2));
        MEMORYSTATUSEX ms; ms.dwLength = sizeof ms; GlobalMemoryStatusEx(&ms);
        G.ring.max_bytes = (size_t)(ms.ullTotalPhys / 2);
        G.desc = VideoDesc(); G.desc.codec = codec; G.desc.w = W; G.desc.h = H; G.desc.fps = fps;
        G.encoder_name = enc.name + (enc.hw ? "" : " (software)"); G.source_name = tg.name;
    }
    enc.sink = [&](Packet p) {
        std::lock_guard<std::mutex> l(G.mu);
        if (G.desc.seq.empty()) G.desc.seq = enc.seq;
        G.ring.push_video(std::move(p));
    };
    G.out_w = W; G.out_h = H; G.fps = fps; G.dropped = 0;
    logf("recording %s via %s, %s, %dx%d -> %dx%d @%d, %d kbps", tg.name.c_str(), cap.backend.c_str(), enc.name.c_str(), sw, sh, W, H, fps, kbps);
    set_message(ST_RECORDING, "");

    Scaler sc; HANDLE tm = CreateWaitableTimerExW(0, 0, 2 /*high resolution*/, TIMER_ALL_ACCESS);
    if (!tm) tm = CreateWaitableTimerW(0, FALSE, 0);
    int64_t epoch = G.epoch, idx = (now100() - epoch) * fps / TPS + 1, stat_t = now100();
    int fresh = 0, encoded = 0, fails = 0; size_t seen_bytes = 0; int64_t lost_since = 0, retry_at = 0;
    // Scaled frames wait here for the encoder; bounded so overload drops frames instead of piling up.
    std::deque<std::pair<Com<IMFSample>, int64_t>> queue; const size_t QMAX = 5; HRESULT sub = S_OK;
    auto feed = [&] { enc.pump(); while (!queue.empty() && enc.ready() && !enc.lost) { sub = enc.submit(queue.front().first, queue.front().second); queue.pop_front(); if (SUCCEEDED(sub)) encoded++; else { G.dropped++; break; } enc.pump(); } };
    while (!G.quit && !G.restart_video) {
        int64_t due = epoch + idx * TPS / fps, n = now100();
        // Sleep to the tick in slices so encoder events are drained promptly.
        while (n < due) {
            feed();
            LARGE_INTEGER w; w.QuadPart = -std::min<int64_t>(due - n, queue.empty() ? 20000 : 5000);
            SetWaitableTimer(tm, &w, 0, 0, 0, FALSE); WaitForSingleObject(tm, 50);
            n = now100();
        }
        if (n - due > TPS / 2) { // system slept or stalled: skip ahead instead of bursting
            int64_t j = (n - epoch) * fps / TPS; bool gap = n - due > 2 * TPS; G.dropped += (int)std::min<int64_t>(j - idx, 100000); idx = j; due = epoch + idx * TPS / fps;
            if (gap) { std::lock_guard<std::mutex> l(G.mu); G.ring.clear(); } // never join footage from before and after a long gap
        }
        feed();
        int r = cap.poll();
        if (r == 1) { fresh++; lost_since = 0; }
        bool lost = r < 0 || G.recapture.exchange(false);
        if (lost && !lost_since) lost_since = n;
        if (lost_since && n >= retry_at) {
            retry_at = n + TPS / 2;
            Target nt = resolve(c.s("source"));
            std::string e; cap.stop();
            if ((nt.wnd || nt.mon) && cap.start(nt, c.i("cursor", 1), fps, e)) { lost_since = 0; set_message(ST_RECORDING, ""); logf("capture recovered"); }
            else if (n - lost_since > TPS) { set_message(ST_UNAVAILABLE, "Lost " + tg.name + ", waiting for it to come back"); }
            if (lost_since && n - lost_since > 5 * TPS) break; // full restart; buffered packets stay saveable until then
        }
        HRESULT dr = dev->GetDeviceRemovedReason();
        if (dr != S_OK || enc.lost) { logf("device/encoder lost 0x%08lx", dr); set_message(ST_ERROR, "The graphics driver was reset. Restarting capture."); break; }
        if (cap.tex) {
            G.src_w = cap.size.w; G.src_h = cap.size.h;
            Com<IMFSample> s; HRESULT h2 = S_OK;
            if (queue.size() >= QMAX) h2 = MF_E_NOTACCEPTING;
            else if (enc.hw) h2 = alloc->AllocateSample(s.put());
            if (h2 == S_OK) {
                D3D11_TEXTURE2D_DESC td; cap.tex->GetDesc(&td);
                if (!sc.ensure(dev, ctx, cap.size.w, cap.size.h, W, H, fps)) h2 = E_FAIL;
                else if (enc.hw) {
                    Com<IMFMediaBuffer> mb; s->GetBufferByIndex(0, mb.put()); auto db = mb.as<IMFDXGIBuffer>();
                    Com<ID3D11Texture2D> dst; UINT sl = 0; db->GetResource(__uuidof(ID3D11Texture2D), dst.vput()); db->GetSubresourceIndex(&sl);
                    h2 = sc.run(cap.tex, dst, sl);
                    DWORD cb = 0; mb->GetMaxLength(&cb); mb->SetCurrentLength(cb);
                } else if (SUCCEEDED(h2 = sc.run(cap.tex, nv12, 0))) {
                    ctx->CopyResource(stage, nv12);
                    D3D11_MAPPED_SUBRESOURCE m;
                    if (SUCCEEDED(h2 = ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m))) {
                        Com<IMFMediaBuffer> mb; BYTE *p; MFCreateMemoryBuffer(W * H * 3 / 2, mb.put()); mb->Lock(&p, 0, 0);
                        for (int y = 0; y < H * 3 / 2; y++) memcpy(p + y * W, (BYTE *)m.pData + y * m.RowPitch, W);
                        mb->Unlock(); mb->SetCurrentLength(W * H * 3 / 2); ctx->Unmap(stage, 0);
                        MFCreateSample(s.put()); s->AddBuffer(mb);
                    }
                }
                if (SUCCEEDED(h2)) { int64_t pts = idx * TPS / fps; s->SetSampleTime(pts); s->SetSampleDuration(TPS / fps); queue.push_back({s, pts}); sub = S_OK; feed(); h2 = sub; if (FAILED(sub)) G.dropped--; }
            }
            if (SUCCEEDED(h2)) fails = 0;
            else {
                G.dropped++;
                if (h2 != MF_E_NOTACCEPTING && h2 != MF_E_SAMPLEALLOCATOR_EMPTY && ++fails == fps * 2) { logf("encode failing 0x%08lx", h2); set_message(ST_ERROR, fmt("Encoding failed (0x%08lx). Restarting capture.", h2)); break; }
            }
        }
        idx++;
        n = now100();
        if (n - stat_t >= TPS) {
            double el = (double)(n - stat_t) / TPS; stat_t = n;
            G.cap_fps10 = (int)(fresh * 10 / el); G.enc_fps10 = (int)(encoded * 10 / el); G.enc_lat_us = (int)(enc.lat / 10); fresh = encoded = 0;
            std::lock_guard<std::mutex> l(G.mu);
            int64_t sp = G.ring.span(); G.kbps = sp > 0 ? (int)(G.ring.bytes * 8.0 / 1000 / ((double)sp / TPS)) : 0; (void)seen_bytes;
            G.ring.keep = (int64_t)G.cfg.i("seconds", 60) * TPS + TPS; G.ring.trim(); // duration changes apply live
        }
    }
    CloseHandle(tm);
    queue.clear(); bool fine = !G.quit && G.status != ST_ERROR && dev->GetDeviceRemovedReason() == S_OK && (vendor == 0x1002 || vendor == 0x1022);
    if (!fine || !enc.keep(key, dev, mgr)) { if (enc.t) enc.t->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0); enc.close(); }
    cap.stop(); sc = Scaler();
    if (alloc) alloc->UninitializeSampleAllocator(); alloc.reset();
    ctx->ClearState(); ctx->Flush(); // releases deferred textures now rather than with the next device
}

void video_thread() {
    RoInitialize(RO_INIT_MULTITHREADED); MFStartup(MF_VERSION, MFSTARTUP_FULL); timeBeginPeriod(1);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    bool was_paused = false; int idle = 0;
    while (!G.quit) {
        G.restart_video = false;
        Config c = cfg_copy();
        if (!c.i("recording", 1)) {
            if (!was_paused) { std::lock_guard<std::mutex> l(G.mu); G.ring.clear(); G.cap_fps10 = G.enc_fps10 = G.kbps = 0; }
            was_paused = true; set_message(ST_PAUSED, ""); if (++idle == 60) spare.drop(); wait_quit(1000); continue;
        }
        was_paused = false; idle = 0;
        if (G.status != ST_UNAVAILABLE && G.status != ST_ERROR) set_message(ST_STARTING, "");
        session(c);
    }
    spare.drop(); timeEndPeriod(1); MFShutdown(); RoUninitialize();
}
