// Clip playback: Media Foundation source reader -> RGBA frames for the UI, audio through WASAPI (audio is the clock).
#include "core.h"
#include <cmath>
#include <deque>

static struct P {
    std::mutex mu; std::thread th; std::atomic<bool> stop{false}, playing{false}; std::atomic<int64_t> seek{-1}, pos{0}, dur{0}; std::atomic<int> vol{100}, max_h{720}, state{0}; // 0 closed 1 opening 2 ready 3 ended 4 error
    Bytes frame; int fw = 0, fh = 0; uint64_t seq = 0, taken = 0; HANDLE shared = 0; DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN; std::atomic<bool> cpu{false}; std::string path, err;
} p;

struct Out { // audio renderer
    Com<IAudioClient> ac; Com<IAudioRenderClient> rc; UINT32 cap = 0; int64_t written = 0, base = 0; bool on = false;
    bool open() {
        Com<IMMDeviceEnumerator> e; Com<IMMDevice> d; CoCreateInstance(__uuidof(MMDeviceEnumerator), 0, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), e.vput());
        if (!e || FAILED(e->GetDefaultAudioEndpoint(eRender, eConsole, d.put())) || FAILED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, 0, ac.vput()))) return false;
        WAVEFORMATEX f{}; f.wFormatTag = 3; f.nChannels = 2; f.nSamplesPerSec = 48000; f.wBitsPerSample = 32; f.nBlockAlign = 8; f.nAvgBytesPerSec = 384000;
        if (FAILED(ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 200 * 10000, 0, &f, 0)) || FAILED(ac->GetBufferSize(&cap)) || FAILED(ac->GetService(__uuidof(IAudioRenderClient), rc.vput()))) { ac.reset(); return false; }
        return true;
    }
    int64_t clock() { UINT32 pad = 0; ac->GetCurrentPadding(&pad); return base + (written - pad) * TPS / 48000; }
    void reset(int64_t t) { ac->Stop(); on = false; ac->Reset(); written = 0; base = t; }
};
static void run(std::string path) {
    CoInitializeEx(0, COINIT_MULTITHREADED); MFStartup(MF_VERSION, MFSTARTUP_FULL);
    auto fail = [&](const char *m, HRESULT hr) { logf("playback: %s 0x%08lx", m, hr); std::lock_guard<std::mutex> l(p.mu); p.err = m; p.state = 4; };
    [&] {
        Com<IMFSourceReader> r; Com<IMFAttributes> at; MFCreateAttributes(at.put(), 3); at->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE); at->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        Com<ID3D11Device> dev; Com<IMFDXGIDeviceManager> mgr; UINT tok;
        if (SUCCEEDED(D3D11CreateDevice(0, D3D_DRIVER_TYPE_HARDWARE, 0, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, 0, 0, D3D11_SDK_VERSION, dev.put(), 0, 0))) { if (auto mt = dev.as<ID3D11Multithread>()) mt->SetMultithreadProtected(TRUE); MFCreateDXGIDeviceManager(&tok, mgr.put()); mgr->ResetDevice(dev, tok); at->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, mgr); }
        const DWORD V = MF_SOURCE_READER_FIRST_VIDEO_STREAM, A = MF_SOURCE_READER_FIRST_AUDIO_STREAM;
        HRESULT hr = MFCreateSourceReaderFromURL(wide(path).c_str(), at, r.put()); if (FAILED(hr)) return fail("This clip could not be opened.", hr);
        Com<IMFMediaType> nt; UINT32 w = 0, h = 0; hr = r->GetNativeMediaType(V, 0, nt.put()); if (FAILED(hr)) return fail("This file has no video.", hr); MFGetAttributeSize(nt, MF_MT_FRAME_SIZE, &w, &h);
        int H = std::min<int>(h, p.max_h), W = (int)((int64_t)w * H / std::max(1u, h)); W &= ~1; H &= ~1;
        auto set_as = [&](const GUID &f, int sw, int sh) { Com<IMFMediaType> mt; MFCreateMediaType(mt.put()); mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); mt->SetGUID(MF_MT_SUBTYPE, f); MFSetAttributeSize(mt, MF_MT_FRAME_SIZE, sw, sh); return r->SetCurrentMediaType(V, 0, mt); };
        auto set = [&](int sw, int sh) { HRESULT x = set_as(MFVideoFormat_ARGB32, sw, sh); return SUCCEEDED(x) ? x : set_as(MFVideoFormat_RGB32, sw, sh); };
        if (FAILED(set(W, H)) && FAILED(hr = set(w, h))) return fail("Windows has no decoder for this clip's codec. Install the HEVC or AV1 extension, or open it externally.", hr);
        Com<IMFMediaType> am; MFCreateMediaType(am.put()); am->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); am->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float); am->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2); am->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000); am->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
        Out out; bool audio = SUCCEEDED(r->SetCurrentMediaType(A, 0, am)) && out.open(); if (!audio) r->SetStreamSelection(A, FALSE);
        PROPVARIANT d; PropVariantInit(&d); if (SUCCEEDED(r->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &d))) p.dur = d.uhVal.QuadPart;
        std::deque<float> q; Com<IMFSample> vs; LONGLONG vt = 0; bool veof = false, aeof = !audio, show_one = true; int64_t skip_to = 0, t0 = now100(), wall_base = 0; bool was = false; p.state = 2;
        // Frames normally stay on the graphics card: three shared textures in turn, handed over once the copy has finished.
        struct Tx { Com<ID3D11Texture2D> t; HANDLE h = 0; ~Tx() { if (h) CloseHandle(h); } }; std::unique_ptr<Tx[]> tx; UINT tw = 0, th_ = 0, ti = 0; DXGI_FORMAT tf = DXGI_FORMAT_UNKNOWN; Com<ID3D11DeviceContext> cx; Com<ID3D11Query> done; if (dev) { dev->GetImmediateContext(cx.put()); D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0}; dev->CreateQuery(&qd, done.put()); }
        auto on_card = [&](IMFSample *s) {
            Com<IMFMediaBuffer> b; Com<ID3D11Texture2D> t; UINT sub = 0; if (p.cpu || !done || FAILED(s->GetBufferByIndex(0, b.put()))) return false; auto db = b.as<IMFDXGIBuffer>(); if (!db || FAILED(db->GetResource(__uuidof(ID3D11Texture2D), t.vput()))) return false; db->GetSubresourceIndex(&sub);
            Com<IMFMediaType> ct; r->GetCurrentMediaType(V, ct.put()); UINT32 cw = 0, ch = 0; MFGetAttributeSize(ct, MF_MT_FRAME_SIZE, &cw, &ch); D3D11_TEXTURE2D_DESC sd; t->GetDesc(&sd); if (!cw || cw > sd.Width || ch > sd.Height) return false;
            if (!tx || tw != cw || th_ != ch || tf != sd.Format) {
                { std::lock_guard<std::mutex> l(p.mu); p.shared = 0; } tx.reset(new Tx[3]); D3D11_TEXTURE2D_DESC d{}; d.Width = cw; d.Height = ch; d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; d.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
                d.Format = sd.Format == DXGI_FORMAT_B8G8R8A8_UNORM ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : sd.Format == DXGI_FORMAT_B8G8R8X8_UNORM ? DXGI_FORMAT_B8G8R8X8_UNORM_SRGB : DXGI_FORMAT_UNKNOWN; if (!d.Format) return false;
                for (int i = 0; i < 3; i++) { HRESULT hr = dev->CreateTexture2D(&d, 0, tx[i].t.put()); auto xr = tx[i].t ? tx[i].t.as<IDXGIResource1>() : Com<IDXGIResource1>(); if (SUCCEEDED(hr)) hr = xr ? xr->CreateSharedHandle(0, DXGI_SHARED_RESOURCE_READ, 0, &tx[i].h) : E_NOINTERFACE; if (FAILED(hr)) { logf("playback: no shared textures 0x%08lx", hr); p.cpu = true; tx.reset(); return false; } }
                tw = cw; th_ = ch; tf = sd.Format; logf("player: %ux%u on the graphics card, format %d", cw, ch, (int)tf);
            }
            ti = (ti + 1) % 3; D3D11_BOX bx{0, 0, 0, cw, ch, 1}; cx->CopySubresourceRegion(tx[ti].t, 0, 0, 0, 0, t, sub, &bx); cx->End(done); cx->Flush(); BOOL ok = FALSE; for (int i = 0; i < 100 && cx->GetData(done, &ok, sizeof ok, 0) == S_FALSE; i++) Sleep(1);
            std::lock_guard<std::mutex> l(p.mu); p.shared = tx[ti].h; p.fmt = tf == DXGI_FORMAT_B8G8R8A8_UNORM ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8X8_UNORM_SRGB; p.fw = cw; p.fh = ch; p.seq++; return true;
        };
        auto present = [&](IMFSample *s) {
            if (on_card(s)) return;
            Com<IMFMediaType> ct; r->GetCurrentMediaType(V, ct.put()); UINT32 cw = 0, ch = 0; MFGetAttributeSize(ct, MF_MT_FRAME_SIZE, &cw, &ch); LONG st = (LONG)MFGetAttributeUINT32(ct, MF_MT_DEFAULT_STRIDE, cw * 4);
            Com<IMFMediaBuffer> b; if (FAILED(s->ConvertToContiguousBuffer(b.put()))) return; BYTE *px; DWORD n; auto b2 = b.as<IMF2DBuffer>(); bool two = b2 && SUCCEEDED(b2->Lock2D(&px, &st)); if (!two && FAILED(b->Lock(&px, 0, &n))) return;
            const BYTE *top = !two && st < 0 ? px + (size_t)(ch - 1) * -st : px;
            { std::lock_guard<std::mutex> l(p.mu); p.frame.resize((size_t)cw * ch * 4); for (UINT32 y = 0; y < ch; y++) { const uint32_t *s4 = (const uint32_t *)(top + (ptrdiff_t)y * st); uint32_t *o = (uint32_t *)&p.frame[(size_t)y * cw * 4]; for (UINT32 x = 0; x < cw; x++) { uint32_t c = s4[x]; o[x] = 0xFF000000u | (c & 0xFF00) | (c >> 16 & 0xFF) | (c & 0xFF) << 16; } } p.shared = 0; p.fw = cw; p.fh = ch; p.seq++; }
            if (two) b2->Unlock2D(); else b->Unlock();
        };
        while (!p.stop) {
            int64_t sk = p.seek.exchange(-1);
            if (sk >= 0) { sk = std::min<int64_t>(sk, std::max<int64_t>(0, p.dur - TPS / 10)); PROPVARIANT v; PropVariantInit(&v); v.vt = VT_I8; v.hVal.QuadPart = sk; r->SetCurrentPosition(GUID_NULL, v); q.clear(); vs.reset(); veof = false; aeof = !audio; skip_to = sk; p.pos = sk; show_one = true; wall_base = sk; t0 = now100(); if (audio) out.reset(sk); if (p.state == 3) p.state = 2; }
            bool play = p.playing;
            if (play != was) { was = play; if (audio) { if (play) { out.ac->Start(); out.on = true; } else { out.ac->Stop(); out.on = false; } } if (play) { t0 = now100(); wall_base = p.pos; } }
            int64_t clk = audio && !(aeof && q.empty()) ? out.clock() : play ? wall_base + now100() - t0 : (int64_t)p.pos; if (play) { if (!(audio && !(aeof && q.empty()))) {} else { wall_base = clk; t0 = now100(); } }
            if (play) p.pos = std::min<int64_t>(clk, p.dur);
            if (audio && !aeof && q.size() < 48000) { // half a second decoded ahead
                DWORD si, fl; LONGLONG ts; Com<IMFSample> s; if (FAILED(r->ReadSample(A, 0, &si, &fl, &ts, s.put())) || fl & MF_SOURCE_READERF_ENDOFSTREAM) aeof = true;
                if (s) { Com<IMFMediaBuffer> b; s->ConvertToContiguousBuffer(b.put()); BYTE *x; DWORD n; if (SUCCEEDED(b->Lock(&x, 0, &n))) { size_t c = n / 4, off = 0; if (ts < skip_to) off = std::min<size_t>(c, (size_t)((skip_to - ts) * 48000 / TPS) * 2); q.insert(q.end(), (float *)x + off, (float *)x + c); b->Unlock(); } }
            }
            if (audio && !q.empty()) { UINT32 pad = 0; out.ac->GetCurrentPadding(&pad); UINT32 n = std::min<UINT32>(out.cap - pad, (UINT32)q.size() / 2); BYTE *b; if (n && SUCCEEDED(out.rc->GetBuffer(n, &b))) { float g = std::pow(p.vol / 100.f, 1.6f); for (UINT32 i = 0; i < n * 2; i++) ((float *)b)[i] = q[i] * g; q.erase(q.begin(), q.begin() + n * 2); out.rc->ReleaseBuffer(n, 0); out.written += n; } }
            if (!vs && !veof) { DWORD si, fl; if (FAILED(r->ReadSample(V, 0, &si, &fl, &vt, vs.put())) || fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) veof = true; if (vs && vt + TPS / 120 < skip_to) { vs.reset(); continue; } }
            bool did = false;
            if (vs && (show_one || (play && vt <= clk + 20000))) { if (show_one || clk - vt < TPS / 10) present(vs); vs.reset(); show_one = false; did = true; }
            if (veof && !vs && play && (clk >= p.dur - TPS / 20 || (aeof && q.empty()))) { p.playing = false; p.state = 3; p.pos = (int64_t)p.dur; }
            if (!did) Sleep(play ? 2 : 12);
        }
    }();
    MFShutdown(); CoUninitialize();
}
void player_shutdown() { p.stop = true; if (p.th.joinable()) p.th.join(); p.stop = false; p.state = 0; p.playing = false; p.pos = 0; std::lock_guard<std::mutex> l(p.mu); p.frame.clear(); p.frame.shrink_to_fit(); p.shared = 0; p.err.clear(); p.fw = 0; p.taken = p.seq; }
void player_cmd(const std::vector<std::string> &a) {
    const std::string &c = a[1]; int64_t v = a.size() > 2 ? atoll(a[2].c_str()) : 0;
    if (c == "open") { player_shutdown(); { std::lock_guard<std::mutex> l(p.mu); p.path = a[2]; } p.state = 1; p.seek = -1; p.dur = 0; p.playing = true; p.th = std::thread(run, a[2]); }
    else if (c == "close") player_shutdown();
    else if (c == "toggle") { if (p.state == 3) p.seek = 0; p.playing = !p.playing; }
    else if (c == "pause") p.playing = false;
    else if (c == "seek") p.seek = v * 10000; else if (c == "cpu") { p.cpu = true; p.seek = (int64_t)p.pos; } else if (c == "vol") p.vol = (int)v; else if (c == "maxh") p.max_h = (int)v;
}
std::string player_json() { std::lock_guard<std::mutex> l(p.mu); return fmt("{\"state\":%d,\"playing\":%s,\"pos_ms\":%lld,\"dur_ms\":%lld,\"error\":\"%s\"}", (int)p.state, p.playing ? "true" : "false", (long long)p.pos / 10000, (long long)p.dur / 10000, jesc(p.err).c_str()); }
// w<<32|h, with the top bit set when `out` got a texture handle instead of pixels; 0 nothing new, 2 `out` is too small.
uint64_t player_frame(uint8_t *out, uint64_t cap) {
    std::lock_guard<std::mutex> l(p.mu); if (p.seq == p.taken || !p.fw) return 0; uint64_t r = (uint64_t)p.fw << 32 | p.fh;
    if (p.shared) { if (cap < 16) return 2; memcpy(out, "BCSHARED", 8); uint32_t v[2] = {(uint32_t)(uintptr_t)p.shared, (uint32_t)p.fmt}; memcpy(out + 8, v, 8); r |= 1ull << 63; }
    else { if (p.frame.size() > cap) return 2; memcpy(out, p.frame.data(), p.frame.size()); }
    p.taken = p.seq; return r;
}
