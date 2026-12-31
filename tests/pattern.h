// Self-drawn capture target: 16-bit frame counter, moving bars, and a flash + beep once a second.
#pragma once
#include <d3d11_1.h>
#include <dxgi1_3.h>
#include <mmsystem.h>
#include <atomic>
#include <cmath>
#include <vector>
static std::atomic<int> want_w{1920}, want_h{1080}, rate{60}, wid{0}; static std::atomic<bool> busy{false}; // busy: moving noise, so the encoder uses all of its bitrate
static std::atomic<bool> alive{true}, open_{true}; static std::atomic<HWND> hw{nullptr};
static void pattern_thread() {
    timeBeginPeriod(1); WNDCLASSW c{}; c.lpfnWndProc = DefWindowProcW; c.hInstance = GetModuleHandleW(0); c.lpszClassName = L"BcPattern"; RegisterClassW(&c);
    ID3D11Device *dev = 0; ID3D11DeviceContext *cx = 0; D3D11CreateDevice(0, D3D_DRIVER_TYPE_HARDWARE, 0, D3D11_CREATE_DEVICE_BGRA_SUPPORT, 0, 0, D3D11_SDK_VERSION, &dev, 0, &cx); ID3D11DeviceContext1 *c1 = 0; if (cx) cx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void **)&c1);
    std::vector<uint8_t> wav(44 + 48000 / 10 * 2); { auto p = [&](int o, uint32_t v) { memcpy(&wav[o], &v, 4); }; memcpy(&wav[0], "RIFF", 4); p(4, wav.size() - 8); memcpy(&wav[8], "WAVEfmt ", 8); p(16, 16); p(20, 0x10001); p(24, 48000); p(28, 96000); p(32, 0x100002); memcpy(&wav[36], "data", 4); p(40, wav.size() - 44); for (int i = 0; i < 4800; i++) { int16_t s = (int16_t)(sin(i * 6.2831853 * 1000 / 48000) * 1600); memcpy(&wav[44 + i * 2], &s, 2); } }
    ID3D11Texture2D *noise = 0; const int NW = 2304, NH = 1296;
    while (alive) {
        if (busy && !noise) { std::vector<uint32_t> px(NW * NH); uint32_t r = 1; for (int y = 0; y < NH; y++) for (int x = 0; x < NW; x++) px[y * NW + x] = (x % 6 || y % 6) ? px[(y - y % 6) * NW + x - x % 6] : (r = r * 1664525u + 1013904223u) >> 4 | 0xFF000000u; D3D11_TEXTURE2D_DESC td{}; td.Width = NW; td.Height = NH; td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1; td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; D3D11_SUBRESOURCE_DATA sd{px.data(), NW * 4, 0}; dev->CreateTexture2D(&td, &sd, &noise); }
        if (!open_) { Sleep(20); continue; }
        int W = want_w, H = want_h; HWND h = CreateWindowExW(WS_EX_NOACTIVATE, L"BcPattern", L"BloodClip test pattern", WS_POPUP, 0, 0, W, H, 0, 0, c.hInstance, 0);
        SetWindowPos(h, HWND_BOTTOM, 0, 0, W, H, SWP_NOACTIVATE | SWP_SHOWWINDOW); hw = h;
        IDXGIDevice *xd; dev->QueryInterface(__uuidof(IDXGIDevice), (void **)&xd); IDXGIAdapter *ad; xd->GetAdapter(&ad); IDXGIFactory2 *f; ad->GetParent(__uuidof(IDXGIFactory2), (void **)&f);
        DXGI_SWAP_CHAIN_DESC1 d{}; d.Width = W; d.Height = H; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1; d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; d.BufferCount = 2; d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; IDXGISwapChain1 *sc = 0; f->CreateSwapChainForHwnd(dev, h, &d, 0, 0, &sc); f->Release(); ad->Release(); xd->Release();
        LARGE_INTEGER fr, t0, t; QueryPerformanceFrequency(&fr); QueryPerformanceCounter(&t0); int64_t n = 0; int beep = -1;
        while (alive && open_ && W == want_w && H == want_h && sc) {
            MSG m; while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
            QueryPerformanceCounter(&t); double s = (double)(t.QuadPart - t0.QuadPart) / fr.QuadPart; if (std::fabs(s * rate - n) > rate / 4.0) n = (int64_t)(s * rate); if (s < (double)n / rate) { Sleep(1); continue; } n++;
            ID3D11Texture2D *bb; sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&bb); ID3D11RenderTargetView *rv; dev->CreateRenderTargetView(bb, 0, &rv);
            const float bg[4] = {0.08f, 0.1f, 0.16f, 1}, wh[4] = {1, 1, 1, 1}, bk[4] = {0, 0, 0, 1}, rd[4] = {1, 0.21f, 0.36f, 1}, gr[4] = {0.1f, 0.8f, 0.4f, 1}; cx->ClearRenderTargetView(rv, bg);
            if (noise && W <= 1920 && H <= 1080) { UINT ox = (UINT)(n * 37 % (NW - W)), oy = (UINT)(n * 23 % (NH - H)); D3D11_BOX bx{ox, oy, 0, ox + W, oy + H, 1}; cx->CopySubresourceRegion(bb, 0, 0, 0, 0, noise, 0, &bx); } bb->Release();
            for (int b = 0; b < 16; b++) { D3D11_RECT r{b * W / 16, 0, (b + 1) * W / 16, H / 8}; c1->ClearView(rv, n >> b & 1 ? wh : bk, &r, 1); }
            for (int k = 0; k < 24; k++) { int x = (int)((n * (3 + k) + k * 97) % W), y = H / 4 + k * H / 50; D3D11_RECT r{x, y, std::min(W, x + W / 12), y + H / 60}; c1->ClearView(rv, k & 1 ? rd : gr, &r, 1); }
            if (s - (int)s < 0.1) { D3D11_RECT r{0, H * 7 / 8, W, H}; c1->ClearView(rv, wh, &r, 1); if ((int)s != beep) { beep = (int)s; PlaySoundW((LPCWSTR)wav.data(), 0, SND_MEMORY | SND_ASYNC | SND_NODEFAULT); } }
            rv->Release(); sc->Present(0, 0); cx->Flush();
        }
        if (sc) sc->Release(); cx->ClearState(); cx->Flush(); hw = nullptr; DestroyWindow(h);
    }
}
