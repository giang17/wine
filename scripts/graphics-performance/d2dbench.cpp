/* d2dbench.cpp -- Direct2D throughput with content that Wine 11.0 upstream draws as well: axis-aligned rectangles, bitmaps, text.
 *   d2dbench.exe run <seconds per scene>      frames per second and CPU time per frame, scenes x render paths, no vsync
 *   d2dbench.exe shot <path> <scene> [<title>]  frame 0 stays on the screen for 4 s, for a picture
 * Paths: hwnd = ID2D1HwndRenderTarget, dxgi = ID2D1DeviceContext on a flip-model swap chain of a D3D11 device. */
#ifndef UNICODE
#define UNICODE
#endif
#define INITGUID
#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwrite.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static const int W = 1190, H = 740;
static const char *scenes[] = { "rects", "bitmaps", "text", "list" }, *paths[] = { "hwnd", "dxgi" };
#define CHECK(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { printf("error %s %#lx\n", #x, hr_); fflush(stdout); ExitProcess(1); } } while (0)
struct Target
{
    ID2D1RenderTarget *rt = nullptr; IDXGISwapChain1 *sc = nullptr; ID2D1DeviceContext *dc = nullptr;
    ID2D1Bitmap *sprite = nullptr; ID2D1SolidColorBrush *brush = nullptr; ID3D11Device *d3d = nullptr;
};
static IDWriteFactory *dw; static IDWriteTextFormat *fmt; static ID2D1Factory1 *d2d;
static void create(Target &t, HWND w, int path)
{
    if (!path)
    {
        ID2D1HwndRenderTarget *h;
        CHECK(d2d->CreateHwndRenderTarget(D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96),
                D2D1::HwndRenderTargetProperties(w, D2D1::SizeU(W, H), D2D1_PRESENT_OPTIONS_IMMEDIATELY), &h));
        t.rt = h;
    }
    else
    {
        IDXGIDevice *xd; IDXGIAdapter *a; IDXGIFactory2 *f; IDXGISurface *s; ID2D1Device *dev; ID2D1Bitmap1 *b;
        CHECK(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &t.d3d, nullptr, nullptr));
        CHECK(t.d3d->QueryInterface(IID_IDXGIDevice, (void **)&xd)); CHECK(xd->GetAdapter(&a)); CHECK(a->GetParent(IID_IDXGIFactory2, (void **)&f));
        DXGI_SWAP_CHAIN_DESC1 d = {}; d.Width = W; d.Height = H; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; d.BufferCount = 2; d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        CHECK(f->CreateSwapChainForHwnd(t.d3d, w, &d, nullptr, nullptr, &t.sc)); CHECK(d2d->CreateDevice(xd, &dev));
        CHECK(dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &t.dc)); CHECK(t.sc->GetBuffer(0, IID_IDXGISurface, (void **)&s));
        CHECK(t.dc->CreateBitmapFromDxgiSurface(s, D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)), &b));
        t.dc->SetTarget(b); t.rt = t.dc;
    }
    UINT32 px[32 * 32];
    for (int i = 0; i < 1024; i++) px[i] = 0xff000000 | (i % 32 * 8) << 16 | (i / 32 * 8) << 8 | (((i ^ i / 32) & 4) ? 0xc0 : 0x20);
    CHECK(t.rt->CreateBitmap(D2D1::SizeU(32, 32), px, 128, D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &t.sprite));
    CHECK(t.rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1), &t.brush));
    t.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
}
static void rect(Target &t, float x, float y, float w, float h, UINT32 c) { t.brush->SetColor(D2D1::ColorF(c)); t.rt->FillRectangle(D2D1::RectF(x, y, x + w, y + h), t.brush); }
static void text(Target &t, const WCHAR *s, float x, float y, float w, UINT32 c) { t.brush->SetColor(D2D1::ColorF(c)); t.rt->DrawText(s, wcslen(s), fmt, D2D1::RectF(x, y, x + w, y + 20), t.brush); }
static void draw(Target &t, int scene, int n)
{
    WCHAR s[64];
    t.rt->BeginDraw(); t.rt->Clear(D2D1::ColorF(0x1b1f24));
    if (scene == 0) for (int i = 0; i < 1000; i++) rect(t, (i % 40) * 29 + n % 8, i / 40 * 29, 24, 24, (i * 2654435761u + n) & 0xffffff);
    if (scene == 1) for (int i = 0; i < 1000; i++) t.rt->DrawBitmap(t.sprite, D2D1::RectF((i % 40) * 29 + n % 8, i / 40 * 29, (i % 40) * 29 + n % 8 + 24, i / 40 * 29 + 24), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    if (scene == 2) for (int i = 0; i < 148; i++) { swprintf(s, 64, L"Preset %d - row %d", (i + n) % 600, i / 4); text(t, s, i % 4 * 290 + 8, i / 4 * 20, 280, 0xe0e4e8); }
    if (scene == 3) for (int r = 0; r < 27; r++)   /* a list like a preset browser: row, icon, four columns, five rating marks */
    {
        int k = (r + n) % 600; float y = r * 27; rect(t, 0, y, W, 26, r & 1 ? 0x20252b : 0x1b1f24); t.rt->DrawBitmap(t.sprite, D2D1::RectF(6, y + 3, 26, y + 23), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        swprintf(s, 64, L"BA - Preset number %d", k); text(t, s, 36, y + 4, 280, 0x38b0ff); text(t, L"Factory/Bass/Electric", 330, y + 4, 260, 0xd0d4d8); text(t, L"Arpeggio", 610, y + 4, 160, 0xd0d4d8); text(t, L"2025-11-13", 790, y + 4, 160, 0xd0d4d8);
        for (int i = 0; i < 5; i++) rect(t, 980 + i * 18, y + 7, 12, 12, i <= k % 5 ? 0x20a8ff : 0x30363c);
    }
    CHECK(t.rt->EndDraw()); if (t.sc) CHECK(t.sc->Present(0, 0));
}
static double cpu() { FILETIME a, b, k, u; GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u); return ((double)k.dwLowDateTime + u.dwLowDateTime) / 1e4 + ((double)k.dwHighDateTime + u.dwHighDateTime) * 429496.7296; }
static double ms() { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return c.QuadPart * 1000.0 / f.QuadPart; }
static void pump() { MSG m; while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } }
int main(int argc, char **argv)
{
    WNDCLASSW c = {}; c.lpfnWndProc = DefWindowProcW; c.lpszClassName = L"d2dbench"; RegisterClassW(&c);
    CHECK(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&dw));
    CHECK(dw->CreateTextFormat(L"Arial", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 14, L"en-us", &fmt));
    CHECK(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, (void **)&d2d));
    bool shot = argc > 3 && !strcmp(argv[1], "shot"); double sec = argc > 2 ? atof(argv[2]) : 2;
    WCHAR title[64] = L"d2dbench"; if (argc > 4) MultiByteToWideChar(CP_ACP, 0, argv[4], -1, title, 64);
    for (int p = 0; p < 2; p++)
    {
        if (shot && strcmp(argv[2], paths[p])) continue;
        RECT r = { 0, 0, W, H }; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
        HWND w = CreateWindowExW(WS_EX_NOACTIVATE, L"d2dbench", title, WS_OVERLAPPEDWINDOW, 100, 60, r.right - r.left, r.bottom - r.top, 0, 0, 0, 0); ShowWindow(w, SW_SHOWNOACTIVATE); pump();
        Target t; create(t, w, p);
        for (int s = 0; s < 4; s++)
        {
            if (shot) { if (!strcmp(argv[3], scenes[s])) for (int i = 0; i < 40; i++) { draw(t, s, 0); pump(); Sleep(100); } continue; }
            double a = ms(); int n = 0; while (ms() - a < 400) { draw(t, s, n++); pump(); }
            n = 0; a = ms(); double c0 = cpu(), e; while ((e = ms() - a) < sec * 1000) { draw(t, s, n++); pump(); }
            printf("%s %s fps %.1f cpu_ms %.3f\n", paths[p], scenes[s], n * 1000 / e, (cpu() - c0) / n); fflush(stdout);
        }
        DestroyWindow(w); pump();
    }
    fflush(stdout); ExitProcess(0);
}
