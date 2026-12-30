// WASAPI loopback + microphone, placed on the QPC timeline, mixed and AAC encoded.
#include "core.h"
#include <audioclientactivationparams_fallback.h>
#include <avrt.h>
#include <cmath>
#include <functiondiscoverykeys_devpkey.h>

static const int RATE = 48000;
// Two seconds of stereo float indexed by absolute sample number since G.epoch.
struct Lane {
    static const int64_t N = RATE * 2;
    std::vector<float> b = std::vector<float>(N * 2);
    std::mutex mu; int64_t cur = -1;
    void write(int64_t idx, const float *p, int n) {
        std::lock_guard<std::mutex> l(mu);
        // Device and QPC clocks drift slowly: follow the device unless it is off by more than 20 ms.
        if (cur < 0 || std::llabs(idx - cur) > RATE / 50) cur = idx;
        for (int i = 0; i < n; i++, cur++) { if (cur < 0) continue; int64_t k = cur % N * 2; b[k] = p ? p[i * 2] : 0; b[k + 1] = p ? p[i * 2 + 1] : 0; }
    }
    void mix(int64_t idx, float *o, int n, float vol) {
        std::lock_guard<std::mutex> l(mu);
        for (int i = 0; i < n; i++) { int64_t k = (idx + i) % N * 2; o[i * 2] += b[k] * vol; o[i * 2 + 1] += b[k + 1] * vol; b[k] = b[k + 1] = 0; }
    }
};
static Lane g_sys, g_mic;

static WAVEFORMATEX float_fmt() { WAVEFORMATEX f{}; f.wFormatTag = 3; f.nChannels = 2; f.nSamplesPerSec = RATE; f.wBitsPerSample = 32; f.nBlockAlign = 8; f.nAvgBytesPerSec = RATE * 8; return f; }
static Com<IMMDeviceEnumerator> enumerator() { Com<IMMDeviceEnumerator> e; CoCreateInstance(__uuidof(MMDeviceEnumerator), 0, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), e.vput()); return e; }
static std::string dev_id(IMMDevice *d) { LPWSTR s = 0; if (!d || FAILED(d->GetId(&s))) return ""; std::string r = utf8(s); CoTaskMemFree(s); return r; }
static std::string dev_name(IMMDevice *d) {
    Com<IPropertyStore> ps; PROPVARIANT v; PropVariantInit(&v); std::string r;
    if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, ps.put())) && SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) r = utf8(v.pwszVal);
    PropVariantClear(&v); return r;
}
std::string list_mics_json() {
    std::string s = "["; auto e = enumerator(); Com<IMMDeviceCollection> c; UINT n = 0;
    if (e && SUCCEEDED(e->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, c.put()))) c->GetCount(&n);
    for (UINT i = 0; i < n; i++) { Com<IMMDevice> d; c->Item(i, d.put()); s += fmt("%s{\"id\":\"%s\",\"name\":\"%s\"}", i ? "," : "", jesc(dev_id(d)).c_str(), jesc(dev_name(d)).c_str()); }
    return s + "]";
}
Com<IMMDevice> find_mic(const std::string &id) {
    auto e = enumerator(); Com<IMMDevice> d; if (!e) return d;
    if (!id.empty()) e->GetDevice(wide(id).c_str(), d.put());
    DWORD st = 0; if (d && (FAILED(d->GetState(&st)) || st != DEVICE_STATE_ACTIVE)) d.reset();
    if (!d) e->GetDefaultAudioEndpoint(eCapture, eConsole, d.put());
    return d;
}

// Process loopback (Windows 10 2004+): only the audio of one process tree.
struct ActDone : IActivateAudioInterfaceCompletionHandler, IAgileObject {
    LONG rc = 1; HANDLE ev = CreateEventW(0, TRUE, FALSE, 0);
    virtual ~ActDone() {}
    STDMETHODIMP QueryInterface(REFIID r, void **o) override { if (r == __uuidof(IUnknown) || r == __uuidof(IActivateAudioInterfaceCompletionHandler)) *o = (IActivateAudioInterfaceCompletionHandler *)this; else if (r == __uuidof(IAgileObject)) *o = (IAgileObject *)this; else { *o = 0; return E_NOINTERFACE; } AddRef(); return S_OK; }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&rc); }
    STDMETHODIMP_(ULONG) Release() override { ULONG n = InterlockedDecrement(&rc); if (!n) { CloseHandle(ev); delete this; } return n; }
    STDMETHODIMP ActivateCompleted(IActivateAudioInterfaceAsyncOperation *) override { SetEvent(ev); return S_OK; }
};
typedef HRESULT(WINAPI *ActFn)(LPCWSTR, REFIID, PROPVARIANT *, IActivateAudioInterfaceCompletionHandler *, IActivateAudioInterfaceAsyncOperation **);
static Com<IAudioClient> process_client(DWORD pid, bool exclude = false) {
    Com<IAudioClient> c; static ActFn fn = (ActFn)(void *)GetProcAddress(LoadLibraryW(L"mmdevapi.dll"), "ActivateAudioInterfaceAsync");
    if (!fn) return c;
    BcLoopbackParams p{1, {pid, exclude ? 1ul : 0ul}}; PROPVARIANT v; PropVariantInit(&v); v.vt = VT_BLOB; v.blob.cbSize = sizeof p; v.blob.pBlobData = (BYTE *)&p;
    ActDone *h = new ActDone; Com<IActivateAudioInterfaceAsyncOperation> op;
    HRESULT hr = fn(L"VAD\\Process_Loopback", __uuidof(IAudioClient), &v, h, op.put()), ar = E_FAIL;
    if (SUCCEEDED(hr) && WaitForSingleObject(h->ev, 3000) == WAIT_OBJECT_0) { Com<IUnknown> u; if (SUCCEEDED(op->GetActivateResult(&ar, u.put())) && SUCCEEDED(ar)) c = u.as<IAudioClient>(); }
    h->Release();
    if (!c) logf("process loopback unavailable 0x%08lx 0x%08lx", hr, ar);
    return c;
}

// Runs one capture stream until `stop` says so or the device disappears.
static bool capture_stream(Com<IAudioClient> ac, bool loopback, bool process, Lane &lane, std::atomic<int> &level, const std::function<bool()> &stop) {
    WAVEFORMATEX f = float_fmt();
    DWORD fl = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | (loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0);
    HRESULT hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, fl, 200 * 10000, 0, &f, 0);
    Com<IAudioCaptureClient> cc;
    if (SUCCEEDED(hr)) hr = ac->GetService(__uuidof(IAudioCaptureClient), cc.vput());
    if (SUCCEEDED(hr)) hr = ac->Start();
    if (FAILED(hr)) { logf("audio stream (loopback=%d) failed 0x%08lx", loopback, hr); return false; }
    int64_t silent_since = now100(); (void)process;
    while (!stop()) {
        UINT32 n = 0; float pk = 0; bool any = false;
        while (SUCCEEDED(hr = cc->GetNextPacketSize(&n)) && n) {
            BYTE *d; DWORD fg; UINT64 dp, qpc;
            if (FAILED(hr = cc->GetBuffer(&d, &n, &fg, &dp, &qpc))) break;
            int64_t t = (fg & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) || !qpc ? now100() - (int64_t)n * TPS / RATE : (int64_t)qpc;
            const float *p = fg & AUDCLNT_BUFFERFLAGS_SILENT ? nullptr : (const float *)d;
            lane.write((t - G.epoch) * RATE / TPS, p, n);
            if (p) for (UINT32 i = 0; i < n * 2; i++) pk = std::max(pk, std::fabs(p[i]));
            cc->ReleaseBuffer(n); any = true;
        }
        if (FAILED(hr)) { logf("audio device lost 0x%08lx", hr); ac->Stop(); return true; }
        if (any) silent_since = now100();
        int target = any ? std::min(1000, (int)(std::sqrt(pk) * 1000)) : now100() - silent_since > TPS / 5 ? 0 : level.load();
        level = target > level ? target : level - (level - target) / 6 - (level > target);
        Sleep(10);
    }
    ac->Stop(); level = 0;
    return true;
}

static void sys_thread() {
    CoInitializeEx(0, COINIT_MULTITHREADED);
    while (!G.quit) {
        Config c = cfg_copy();
        if (!c.i("sys_audio", 1) || !c.i("recording", 1)) { G.sys_ok = 0; Sleep(200); continue; }
        auto e = enumerator(); Com<IMMDevice> d; Com<IAudioClient> ac; std::string id;
        bool proc = false; DWORD pid = (DWORD)c.i("audio_pid");
        if (!pid && c.i("app_audio") && c.s("source").compare(0, 7, "window:") == 0) {
            std::string exe = c.s("source").substr(7); exe = exe.substr(0, exe.find('|'));
            struct X { std::string exe; DWORD pid; } x{exe, 0};
            EnumWindows([](HWND h, LPARAM l) -> BOOL { auto &x = *(X *)l; if (!IsWindowVisible(h)) return TRUE; DWORD p; GetWindowThreadProcessId(h, &p); HANDLE q = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, p); wchar_t b[MAX_PATH]; DWORD n = MAX_PATH; bool hit = q && QueryFullProcessImageNameW(q, 0, b, &n) && !_stricmp(utf8(std::wstring(b, n)).substr(utf8(std::wstring(b, n)).find_last_of('\\') + 1).c_str(), x.exe.c_str()); if (q) CloseHandle(q); if (hit) { x.pid = p; return FALSE; } return TRUE; }, (LPARAM)&x);
            pid = x.pid;
        }
        if (pid) { ac = process_client(pid); proc = !!ac; }
        // Everything except our own process, so the save sound never ends up in the next clip.
        if (!ac && !pid) { ac = process_client(GetCurrentProcessId(), true); proc = !!ac; }
        if (!ac) { if (e) e->GetDefaultAudioEndpoint(eRender, eConsole, d.put()); if (d) { id = dev_id(d); d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, 0, ac.vput()); } }
        if (!ac) { G.sys_ok = 0; Sleep(1000); continue; }
        G.sys_ok = proc ? 2 : 1; int64_t chk = now100();
        bool ok = capture_stream(ac, true, proc, g_sys, G.sys_level, [&] {
            if (G.quit || G.restart_audio) return true;
            if (now100() - chk < TPS) return false;
            chk = now100(); Config k = cfg_copy();
            if (!k.i("sys_audio", 1) || !k.i("recording", 1) || k.i("app_audio") != c.i("app_audio") || k.s("source") != c.s("source")) return true;
            if (proc) return false;
            Com<IMMDevice> n; if (e) e->GetDefaultAudioEndpoint(eRender, eConsole, n.put()); // follow the default output
            return n && dev_id(n) != id; });
        G.restart_audio = false;
        if (!ok) { G.sys_ok = 0; Sleep(1000); }
    }
    CoUninitialize();
}
void mic_thread() {
    CoInitializeEx(0, COINIT_MULTITHREADED);
    auto wanted = [](const Config &c) { return (c.i("mic") && c.i("recording", 1)) || G.mic_preview > 0; };
    while (!G.quit) {
        Config c = cfg_copy();
        if (!wanted(c)) { G.mic_ok = 0; G.mic_level = 0; Sleep(150); continue; }
        if (G.test && !c.s("test_mic_hz").empty()) { // simulated input: a tone on the same clock, no device opened
            G.mic_ok = 1; double hz = c.i("test_mic_hz"); int64_t at = (now100() - G.epoch) * RATE / TPS; std::vector<float> f(960);
            for (int i = 0; i < 480; i++) f[i * 2] = f[i * 2 + 1] = (float)(0.25 * std::sin(6.283185307 * hz * (double)((at + i) % RATE) / RATE)); g_mic.write(at, f.data(), 480); G.mic_level = 500; Sleep(9); continue; }
        auto d = find_mic(c.s("mic_dev")); Com<IAudioClient> ac;
        if (d) d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, 0, ac.vput());
        if (!ac) { G.mic_ok = -1; Sleep(1000); continue; }
        G.mic_ok = 1;
        if (!capture_stream(ac, false, false, g_mic, G.mic_level, [&] { Config k = cfg_copy(); return G.quit || G.restart_mic.exchange(false) || !wanted(k) || k.s("mic_dev") != c.s("mic_dev"); })) { G.mic_ok = -1; Sleep(1000); }
    }
    CoUninitialize();
}

void audio_thread() {
    CoInitializeEx(0, COINIT_MULTITHREADED); MFStartup(MF_VERSION, MFSTARTUP_FULL);
    std::thread st(sys_thread), mt(mic_thread);
    DWORD ti = 0; HANDLE av = AvSetMmThreadCharacteristicsW(L"Audio", &ti);
    Com<IMFTransform> t; MFT_REGISTER_TYPE_INFO in{MFMediaType_Audio, MFAudioFormat_PCM}, out{MFMediaType_Audio, MFAudioFormat_AAC};
    IMFActivate **a = 0; UINT32 na = 0; MFTEnumEx(MFT_CATEGORY_AUDIO_ENCODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER, &in, &out, &a, &na);
    for (UINT32 i = 0; i < na; i++) { if (!t) a[i]->ActivateObject(__uuidof(IMFTransform), t.vput()); a[i]->Release(); }
    CoTaskMemFree(a);
    HRESULT hr = t ? S_OK : E_NOINTERFACE;
    if (t) {
        Com<IMFMediaType> i, o; MFCreateMediaType(i.put()); MFCreateMediaType(o.put());
        for (IMFMediaType *m : {i.p, o.p}) { m->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); m->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, RATE); m->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2); m->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); }
        i->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM); i->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4); i->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, RATE * 4);
        o->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC); o->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 20000);
        if (SUCCEEDED(hr = t->SetInputType(0, i, 0))) hr = t->SetOutputType(0, o, 0);
        if (SUCCEEDED(hr)) { t->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0); t->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0); }
    }
    if (FAILED(hr)) logf("AAC encoder unavailable 0x%08lx; clips will have no audio", hr);
    // Blocks are mixed 120 ms behind real time so late device packets still land in place.
    int64_t idx = (now100() - G.epoch) * RATE / TPS; idx -= idx % 1024; std::vector<float> m(2048); std::vector<Bytes> pcm;
    while (!G.quit) {
        int64_t avail = (now100() - G.epoch) * RATE / TPS - RATE * 12 / 100;
        if (avail < idx + 1024) { Sleep(8); continue; }
        if (avail - idx > RATE) { idx = avail - avail % 1024; }
        Config c = cfg_copy();
        std::fill(m.begin(), m.end(), 0.f);
        g_sys.mix(idx, m.data(), 1024, c.i("sys_audio", 1) ? c.i("sys_vol", 100) / 100.f : 0);
        g_mic.mix(idx, m.data(), 1024, c.i("mic") ? c.i("mic_vol", 100) / 100.f : 0);
        bool on = c.i("recording", 1) && (c.i("sys_audio", 1) || c.i("mic"));
        if (SUCCEEDED(hr) && on) {
            Com<IMFMediaBuffer> b; MFCreateMemoryBuffer(4096, b.put()); BYTE *p; b->Lock(&p, 0, 0);
            for (int k = 0; k < 2048; k++) { float v = m[k]; v = v > 0.9f ? 0.9f + 0.1f * std::tanh((v - 0.9f) * 10) : v < -0.9f ? -0.9f + 0.1f * std::tanh((v + 0.9f) * 10) : v; ((int16_t *)p)[k] = (int16_t)(v * 32767); }
            b->Unlock(); b->SetCurrentLength(4096);
            Com<IMFSample> s; MFCreateSample(s.put()); s->AddBuffer(b); s->SetSampleTime(idx * TPS / RATE); s->SetSampleDuration(1024 * TPS / RATE);
            t->ProcessInput(0, s, 0);
            for (;;) {
                Com<IMFSample> os; Com<IMFMediaBuffer> ob; MFCreateSample(os.put()); MFCreateMemoryBuffer(8192, ob.put()); os->AddBuffer(ob);
                MFT_OUTPUT_DATA_BUFFER db{}; db.pSample = os; DWORD fl;
                HRESULT h = t->ProcessOutput(0, 1, &db, &fl); if (db.pEvents) db.pEvents->Release();
                if (FAILED(h)) break;
                LONGLONG ts = 0; os->GetSampleTime(&ts); DWORD n; ob->Lock(&p, 0, &n);
                Packet k; k.pts = ts; k.key = true; k.d = std::make_shared<Bytes>(p, p + n); ob->Unlock();
                std::lock_guard<std::mutex> l(G.mu); G.ring.push_audio(std::move(k));
                // Without video (starting up) keep only a short tail so memory stays bounded.
                if (G.ring.v.empty()) while (G.ring.a.size() > 100) { G.ring.bytes -= G.ring.a.front().d->size(); G.ring.a.pop_front(); }
            }
        }
        idx += 1024;
    }
    st.join(); mt.join(); if (av) AvRevertMmThreadCharacteristics(av);
    t.reset(); MFShutdown(); CoUninitialize();
}

// Plays a quiet 15 kHz tone and measures it through both loopback modes. Samples are discarded.
std::string exclusion_selftest() {
    std::string out; CoInitializeEx(0, COINIT_MULTITHREADED); std::vector<uint8_t> w(44 + RATE * 4); uint32_t n = RATE * 4; auto u = [&](int at, uint32_t v) { memcpy(&w[at], &v, 4); };
    memcpy(&w[0], "RIFF", 4); u(4, 36 + n); memcpy(&w[8], "WAVEfmt ", 8); u(16, 16); u(20, 1 | 1 << 16); u(24, RATE); u(28, RATE * 2); u(32, 2 | 16 << 16); memcpy(&w[36], "data", 4); u(40, n);
    for (int i = 0; i < RATE * 2; i++) { int16_t v = (int16_t)(700 * std::sin(6.283185307 * 15000 * i / RATE)); memcpy(&w[44 + i * 2], &v, 2); }
    for (int ex = 0; ex < 2; ex++) {
        auto ac = process_client(GetCurrentProcessId(), ex); if (!ac) { out += ex ? " exclude=unavailable" : "include=unavailable"; continue; }
        PlaySoundW((LPCWSTR)w.data(), 0, SND_MEMORY | SND_ASYNC); WAVEFORMATEX f = float_fmt(); HANDLE ev = CreateEventW(0, FALSE, FALSE, 0); Com<IAudioCaptureClient> cc; double re = 0, im = 0; int64_t k = 0;
        if (SUCCEEDED(ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, &f, 0)) && SUCCEEDED(ac->SetEventHandle(ev)) && SUCCEEDED(ac->GetService(__uuidof(IAudioCaptureClient), cc.vput()))) {
            ac->Start(); int64_t t0 = now100();
            while (now100() - t0 < TPS * 12 / 10) { WaitForSingleObject(ev, 20); BYTE *d; UINT32 c; DWORD fl; while (cc->GetBuffer(&d, &c, &fl, 0, 0) == S_OK) { for (UINT32 i = 0; i < c; i++, k++) if (!(fl & AUDCLNT_BUFFERFLAGS_SILENT)) { double a = 6.283185307 * 15000 * (k % RATE) / RATE, x = ((float *)d)[i * 2]; re += x * std::cos(a); im += x * std::sin(a); } cc->ReleaseBuffer(c); } }
            ac->Stop(); }
        CloseHandle(ev); PlaySoundW(0, 0, 0); out += fmt(ex ? " exclude=%.6f" : "include=%.6f", k ? 2 * std::sqrt(re * re + im * im) / k : -1.0); Sleep(150);
    }
    return out;
}
