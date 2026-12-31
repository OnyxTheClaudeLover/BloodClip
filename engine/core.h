// Shared state for the BloodClip media engine (Windows only).
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <initguid.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <mferror.h>
#include <codecapi.h>
#include <strmif.h>
#include <mmsystem.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "mp4.h"

__CRT_UUID_DECL(ICodecAPI, 0x901db4c7, 0x31ce, 0x41a2, 0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda)

template <class T> struct Com {
    T *p = nullptr;
    Com() {}
    Com(T *q) : p(q) { if (p) p->AddRef(); }
    Com(const Com &o) : p(o.p) { if (p) p->AddRef(); }
    Com(Com &&o) : p(o.p) { o.p = nullptr; }
    ~Com() { reset(); }
    Com &operator=(Com o) { std::swap(p, o.p); return *this; }
    void reset() { if (p) { T *q = p; p = nullptr; q->Release(); } }
    T **put() { reset(); return &p; }
    void **vput() { return (void **)put(); }
    T *operator->() const { return p; }
    operator T *() const { return p; }
    template <class U> Com<U> as() const { Com<U> u; if (p) p->QueryInterface(__uuidof(U), u.vput()); return u; }
};

inline std::wstring wide(const std::string &s) { int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), 0, 0); std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n); return w; }
inline std::string utf8(const std::wstring &w) { int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), 0, 0, 0, 0); std::string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, 0, 0); return s; }
std::string jesc(const std::string &s);
std::string fmt(const char *f, ...);
void logf(const char *f, ...);
inline int64_t now100() { static LARGE_INTEGER fr = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }(); LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart / fr.QuadPart * TPS + t.QuadPart % fr.QuadPart * TPS / fr.QuadPart; }

struct Config {
    std::map<std::string, std::string> kv;
    std::string s(const char *k, const char *d = "") const { auto i = kv.find(k); return i == kv.end() ? d : i->second; }
    int i(const char *k, int d = 0) const { auto x = kv.find(k); return x == kv.end() || x->second.empty() ? d : atoi(x->second.c_str()); }
};

enum Status { ST_OFF = 0, ST_STARTING, ST_RECORDING, ST_PAUSED, ST_UNAVAILABLE, ST_ERROR };

struct Shared {
    std::mutex mu;            // guards cfg, ring, desc, strings below
    Config cfg;
    Ring ring;
    VideoDesc desc;
    int64_t epoch = 0;
    std::string message, source_name, encoder_name, game;
    std::vector<std::string> events;
    std::string data_dir;

    std::atomic<bool> quit{false}, restart_video{false}, recapture{false}, restart_audio{false}, restart_mic{false}, restart_voice{false};
    std::atomic<bool> sys_light{false}, sys_hc{false}, sys_calm{false}, ovl_excluded{false}, test{false};
    std::atomic<int> ovl_ms{-1}, sounds_played{0}; std::atomic<HMONITOR> cap_mon{nullptr};
    std::atomic<int> status{ST_OFF}, src_w{0}, src_h{0}, out_w{0}, out_h{0}, fps{0};
    std::atomic<int> cap_fps10{0}, enc_fps10{0}, dropped{0}, enc_lat_us{0}, save_ms{-1}, saving{0}, kbps{0};
    std::atomic<int> mic_level{0}, sys_level{0}, sys_ok{0}, mic_ok{0};
    std::atomic<int> cpu10{0}, gpu10{-1}, ram10{0}, sys_ram_mb{0}, hk_err{0};
    std::atomic<int> voice_state{0}; // 0 off, 1 listening, 2 no recognizer, 3 no microphone, 4 error
    std::atomic<int> voice_conf{0}, voice_test{0}, mic_preview{0};
    std::string voice_heard;
    std::atomic<HWND> main_hwnd{nullptr}, msg_hwnd{nullptr};
};
extern Shared G;
Config cfg_copy();
void set_message(int status, const std::string &m);
void push_event(const std::string &e);
// feedback.cpp
void toast(const char *kind, const std::string &text);
void overlay_thread();
bool play_sound(const char *event, bool preview = false);
bool sound_readable(const std::string &path);
void preload_sounds();

// capture.cpp
void video_thread();
std::string list_sources_json();
std::string list_encoders_json();
// spool.cpp
Store *spool(uint64_t need); // where the replay is kept, or null when the drive has no room and it stays in memory
void spool_close();
uint64_t spool_bytes();
void memory_thread();
// audio.cpp
void audio_thread();
void mic_thread();
std::string list_mics_json();
std::string exclusion_selftest();
Com<IMMDevice> find_mic(const std::string &id);
// save.cpp
void request_save(const char *why);
void save_thread();
// voice.cpp
void voice_thread();
std::string voice_selftest(const std::string &phrase);
// shell.cpp
void shell_thread(HANDLE ready);
ULONGLONG free_bytes(const Config &c, ULONGLONG real);
void begin_hotkey_capture();
std::string take_hotkey_capture();
void attach_main(const std::string &title);
std::string foreground_game();
std::string placement();
// library.cpp
void library_thread();
void lib_scan();
std::string lib_json();
uint64_t lib_thumb(const std::string &path, uint8_t *out, uint64_t cap);
// player.cpp
void player_cmd(const std::vector<std::string> &a);
std::string player_json();
uint64_t player_frame(uint8_t *out, uint64_t cap);
void player_shutdown();
