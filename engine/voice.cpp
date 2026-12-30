// Offline voice commands using the speech recognizer built into Windows (SAPI 5), restricted to the
// user's phrases by a command grammar. Audio is never stored.
#include "core.h"
#include <sapi.h>
#ifndef SPERR_NOT_FOUND
#define SPERR_NOT_FOUND ((HRESULT)0x8004503A)
#endif

static const GUID FMT_WAVEEX = {0xC31ADBAE, 0x527F, 0x4ff5, {0xA2, 0x30, 0xF6, 0x2B, 0xB6, 0x1F, 0xF7, 0x0C}};
static std::vector<std::wstring> phrases(const Config &c) {
    std::vector<std::wstring> o; std::string s = c.s("phrases", "clip that|save clip|blood clip"), w;
    for (char ch : s + "|") { if (ch == '|') { if (!w.empty()) o.push_back(wide(w)); w.clear(); } else w += ch; }
    return o;
}
struct Recog {
    Com<ISpRecognizer> r; Com<ISpRecoContext> x; Com<ISpRecoGrammar> g;
    HRESULT open(const Config &c, IUnknown *input) {
        HRESULT hr = CoCreateInstance(CLSID_SpInprocRecognizer, 0, CLSCTX_ALL, __uuidof(ISpRecognizer), r.vput()); if (FAILED(hr)) return hr;
        Com<ISpObjectTokenCategory> cat; Com<IEnumSpObjectTokens> en; Com<ISpObjectToken> tk;
        hr = CoCreateInstance(CLSID_SpObjectTokenCategory, 0, CLSCTX_ALL, __uuidof(ISpObjectTokenCategory), cat.vput());
        if (SUCCEEDED(hr)) hr = cat->SetId(SPCAT_RECOGNIZERS, FALSE);
        // Prefer an English recognizer; the default phrases are English.
        if (SUCCEEDED(hr) && (cat->EnumTokens(L"Language=409", L"Language=809", en.put()) != S_OK || en->Next(1, tk.put(), 0) != S_OK)) { en.reset(); if (cat->EnumTokens(0, 0, en.put()) != S_OK || en->Next(1, tk.put(), 0) != S_OK) return SPERR_NOT_FOUND; }
        if (FAILED(hr)) return hr;
        if (FAILED(hr = r->SetRecognizer(tk))) return hr;
        if (FAILED(hr = r->SetInput(input, TRUE))) return hr;
        // Sensitivity 0..100 maps to the engine's own rejection threshold (inverted).
        if (auto p = r.as<ISpProperties>()) p->SetPropertyNum(L"CFGConfidenceRejectionThreshold", 100 - std::max(0, std::min(100, c.i("voice_sens", 60))));
        if (FAILED(hr = r->CreateRecoContext(x.put()))) return hr;
        x->SetNotifyWin32Event(); ULONGLONG in = SPFEI(SPEI_RECOGNITION) | SPFEI(SPEI_FALSE_RECOGNITION) | SPFEI(SPEI_END_SR_STREAM); x->SetInterest(in, in);
        if (FAILED(hr = x->CreateGrammar(1, g.put()))) return hr;
        WORD lang = MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US); LPWSTR ls = 0; Com<ISpDataKey> at;
        if (SUCCEEDED(tk->OpenKey(L"Attributes", at.put())) && SUCCEEDED(at->GetStringValue(L"Language", &ls))) { lang = (WORD)wcstoul(ls, 0, 16); CoTaskMemFree(ls); }
        g->ResetGrammar(lang); SPSTATEHANDLE st;
        if (FAILED(hr = g->GetRule(L"cmd", 1, SPRAF_TopLevel | SPRAF_Active | SPRAF_Dynamic, TRUE, &st))) return hr;
        for (auto &p : phrases(c)) { hr = g->AddWordTransition(st, 0, p.c_str(), L" ", SPWT_LEXICAL, 1.f, 0); if (FAILED(hr)) logf("phrase rejected 0x%08lx", hr); }
        if (FAILED(hr = g->Commit(0)) || FAILED(hr = g->SetRuleState(0, 0, SPRS_ACTIVE))) return hr;
        return r->SetRecoState(SPRST_ACTIVE);
    }
    // 1 recognized, -1 stream ended, 0 nothing
    int next(int ms, std::string &text, float &conf) {
        x->WaitForNotifyEvent(ms); SPEVENT e; ULONG n = 0; memset(&e, 0, sizeof e);
        while (x->GetEvents(1, &e, &n) == S_OK && n) {
            int id = e.eEventId; int got = 0;
            if (e.elParamType == SPET_LPARAM_IS_OBJECT && e.lParam) {
                Com<ISpRecoResult> rr; rr.p = (ISpRecoResult *)e.lParam; SPPHRASE *p = 0; LPWSTR t = 0;
                if (SUCCEEDED(rr->GetPhrase(&p)) && p) { conf = p->Rule.SREngineConfidence; if (SUCCEEDED(rr->GetText(SP_GETWHOLEPHRASE, SP_GETWHOLEPHRASE, TRUE, &t, 0)) && t) { text = utf8(t); CoTaskMemFree(t); } CoTaskMemFree(p); got = id == SPEI_RECOGNITION ? 1 : 0; }
            }
            if (got) return 1; if (id == SPEI_END_SR_STREAM) return -1;
            memset(&e, 0, sizeof e);
        }
        return 0;
    }
};
// SAPI names audio inputs by its own tokens; match the chosen WASAPI endpoint through its id.
static Com<ISpObjectToken> input_token(const std::string &dev) {
    Com<ISpObjectTokenCategory> cat; Com<IEnumSpObjectTokens> en; Com<ISpObjectToken> t, first;
    if (FAILED(CoCreateInstance(CLSID_SpObjectTokenCategory, 0, CLSCTX_ALL, __uuidof(ISpObjectTokenCategory), cat.vput())) || FAILED(cat->SetId(SPCAT_AUDIOIN, FALSE))) return first;
    if (dev.empty()) { LPWSTR id = 0; if (SUCCEEDED(cat->GetDefaultTokenId(&id)) && id) { Com<ISpObjectToken> d; if (SUCCEEDED(CoCreateInstance(CLSID_SpObjectToken, 0, CLSCTX_ALL, __uuidof(ISpObjectToken), d.vput())) && SUCCEEDED(d->SetId(0, id, FALSE))) first = d; CoTaskMemFree(id); } if (first) return first; }
    if (FAILED(cat->EnumTokens(0, 0, en.put())) || !en) return first;
    std::wstring want = wide(dev); while (en->Next(1, t.put(), 0) == S_OK) { if (!first) first = t; for (const wchar_t *k : {L"DeviceId", L"DeviceName"}) { LPWSTR v = 0; if (SUCCEEDED(t->GetStringValue(k, &v)) && v) { bool hit = !want.empty() && std::wstring(v).find(want) != std::wstring::npos; CoTaskMemFree(v); if (hit) return t; } } }
    return first;
}
void voice_thread() {
    CoInitializeEx(0, COINIT_MULTITHREADED);
    while (!G.quit) {
        Config c = cfg_copy(); bool on = c.i("voice") || G.voice_test > 0;
        if (!on) { G.voice_state = 0; Sleep(150); continue; }
        G.restart_voice = false; Recog v; auto tk = input_token(c.s("mic_dev"));
        if (!tk) { G.voice_state = 3; Sleep(1500); continue; }
        HRESULT hr = v.open(c, tk);
        if (FAILED(hr)) { logf("voice recognizer failed 0x%08lx", hr); G.voice_state = hr == SPERR_NOT_FOUND || hr == REGDB_E_CLASSNOTREG ? 2 : hr == (HRESULT)0x80045003 || hr == (HRESULT)0x80045050 ? 3 : 4; for (int i = 0; i < 30 && !G.quit && !G.restart_voice; i++) Sleep(100); continue; }
        G.voice_state = 1; int64_t last = 0; logf("voice listening");
        while (!G.quit && !G.restart_voice) {
            Config k = cfg_copy(); if (!k.i("voice") && G.voice_test <= 0) break;
            std::string t; float cf = 0; int r = v.next(200, t, cf);
            if (r < 0) break; if (r != 1) continue;
            int pct = (int)(cf * 100 + 0.5f); { std::lock_guard<std::mutex> l(G.mu); G.voice_heard = t; } G.voice_conf = pct;
            bool pass = pct >= k.i("voice_conf", 70); logf("voice \"%s\" %d%%%s", t.c_str(), pct, pass ? "" : " (below threshold)");
            push_event(fmt("voice\t%s\t%d\t%d", t.c_str(), pct, pass));
            if (!pass || G.voice_test > 0) continue; // testing never saves clips
            if (last && now100() - last < (int64_t)k.i("voice_cooldown", 5) * TPS) continue;
            last = now100(); request_save("voice");
        }
    }
    CoUninitialize();
}
// Speaks `phrase` into memory with the Windows voice and recognizes it with the same grammar. No microphone involved.
std::string voice_selftest(const std::string &phrase) {
    CoInitializeEx(0, COINIT_MULTITHREADED); std::string out = "error"; {
        Com<IStream> mem; CreateStreamOnHGlobal(0, TRUE, mem.put()); Com<ISpStream> sp; Com<ISpVoice> vo; HRESULT hr = CoCreateInstance(CLSID_SpStream, 0, CLSCTX_ALL, __uuidof(ISpStream), sp.vput());
        WAVEFORMATEX f{WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0};
        if (SUCCEEDED(hr)) hr = sp->SetBaseStream(mem, FMT_WAVEEX, &f);
        if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_SpVoice, 0, CLSCTX_ALL, __uuidof(ISpVoice), vo.vput());
        if (SUCCEEDED(hr)) hr = vo->SetOutput(sp, FALSE);
        if (SUCCEEDED(hr)) hr = vo->Speak((L"<silence msec=\"600\"/>" + wide(phrase) + L"<silence msec=\"1200\"/>").c_str(), SPF_IS_XML, 0);
        if (SUCCEEDED(hr)) { LARGE_INTEGER z; z.QuadPart = 0; sp->Seek(z, STREAM_SEEK_SET, 0); Recog r; Config c = cfg_copy(); hr = r.open(c, sp);
            if (SUCCEEDED(hr)) { out = "none"; for (int i = 0; i < 40; i++) { std::string t; float cf = 0; int k = r.next(250, t, cf); if (k == 1) { out = fmt("%s|%.2f", t.c_str(), cf); break; } if (k < 0) break; } } }
        if (FAILED(hr)) out = fmt("error 0x%08lx", hr);
    }
    CoUninitialize(); return out;
}
