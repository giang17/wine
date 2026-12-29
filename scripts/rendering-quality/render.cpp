/* render.cpp -- draws the same two pictures with Direct2D on every system: "shapes" with parts of a plug-in
 * interface, "text" with a font from a file. The result is written as PPM, so the systems are compared pixel by pixel.
 *   render.exe shapes out.ppm
 *   render.exe text out.ppm font.ttf
 * The target is an opaque WIC bitmap: no window, no compositor. Antialiasing and text settings are the defaults. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include <wincodec.h>
#include <d2d1_1.h>
#include <dwrite.h>

#define CHECK(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { fprintf(stderr, "%s: %#lx\n", #x, (long)hr_); return 1; } } while (0)

static ID2D1Factory1 *factory;
static ID2D1RenderTarget *rt;
static ID2D1SolidColorBrush *brush;
static int failures;

static D2D1_COLOR_F rgb(unsigned int c) { return D2D1::ColorF(c, 1.0f); }
static ID2D1Brush *color(unsigned int c) { brush->SetColor(rgb(c)); return brush; }
static D2D1_POINT_2F pt(float x, float y) { return D2D1::Point2F(x, y); }
static void note(const char *what, HRESULT hr) { if (FAILED(hr)) { printf("%s failed: %#lx\n", what, (long)hr); ++failures; } }

static ID2D1LinearGradientBrush *gradient(D2D1_POINT_2F a, D2D1_POINT_2F b, const D2D1_GRADIENT_STOP *stops, UINT count,
        D2D1_EXTEND_MODE mode)
{
    ID2D1GradientStopCollection *collection = NULL;
    ID2D1LinearGradientBrush *ret = NULL;
    HRESULT hr = rt->CreateGradientStopCollection(stops, count, D2D1_GAMMA_2_2, mode, &collection);
    if (SUCCEEDED(hr))
        hr = rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(a, b), collection, &ret);
    note("gradient", hr);
    return ret;
}

static ID2D1StrokeStyle *style(D2D1_CAP_STYLE cap, D2D1_DASH_STYLE dash)
{
    ID2D1StrokeStyle *ret = NULL;
    factory->CreateStrokeStyle(D2D1::StrokeStyleProperties(cap, cap, cap, D2D1_LINE_JOIN_ROUND, 10.0f, dash, 0.0f), NULL, 0, &ret);
    return ret;
}

/* The value ring of a knob: an arc from the lower left, clockwise, value 0..1 of 270 degrees. */
static void ring(float cx, float cy, float r, float value, float width, unsigned int c, ID2D1StrokeStyle *s)
{
    const float pi = 3.14159265f, a0 = 0.75f * pi, a1 = a0 + 1.5f * pi * value;
    ID2D1PathGeometry *geometry = NULL;
    ID2D1GeometrySink *sink = NULL;
    factory->CreatePathGeometry(&geometry);
    geometry->Open(&sink);
    sink->BeginFigure(pt(cx + r * cosf(a0), cy + r * sinf(a0)), D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment(pt(cx + r * cosf(a1), cy + r * sinf(a1)), D2D1::SizeF(r, r), 0.0f,
            D2D1_SWEEP_DIRECTION_CLOCKWISE, 1.5f * value > 1.0f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    note("arc", sink->Close());
    rt->DrawGeometry(geometry, color(c), width, s);
    sink->Release();
    geometry->Release();
}

static void knob(float cx, float cy, float value, unsigned int c, ID2D1StrokeStyle *round)
{
    const float pi = 3.14159265f, a = 0.75f * pi + 1.5f * pi * value;
    ring(cx, cy, 25.0f, 1.0f, 4.0f, 0x3a4150, round);
    ring(cx, cy, 25.0f, value, 4.0f, c, round);
    rt->FillEllipse(D2D1::Ellipse(pt(cx, cy), 17.0f, 17.0f), color(0x4a5264));
    rt->DrawEllipse(D2D1::Ellipse(pt(cx, cy), 17.0f, 17.0f), color(0x6b7488), 1.0f);
    rt->DrawLine(pt(cx + 5.0f * cosf(a), cy + 5.0f * sinf(a)), pt(cx + 14.0f * cosf(a), cy + 14.0f * sinf(a)), color(0xffffff), 2.5f, round);
}

static void panel(float x, float y, float w, float h)
{
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 7.0f, 7.0f), color(0x232833));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 0.5f, y + 0.5f, x + w - 0.5f, y + h - 0.5f), 7.0f, 7.0f), color(0x434b5c), 1.0f);
}

static int draw_shapes(void)
{
    ID2D1StrokeStyle *round = style(D2D1_CAP_STYLE_ROUND, D2D1_DASH_STYLE_SOLID), *dash = style(D2D1_CAP_STYLE_FLAT, D2D1_DASH_STYLE_DASH);
    ID2D1GeometrySink *sink = NULL;
    ID2D1PathGeometry *g = NULL;

    /* knobs */
    panel(8, 8, 264, 76);
    knob(46, 46, 0.30f, 0x4cc2ff, round);
    knob(108, 46, 0.62f, 0xffb454, round);
    knob(170, 46, 0.85f, 0x8ee07a, round);
    knob(232, 46, 0.50f, 0xff6f91, round);

    /* envelope: filled path, solid outline, dashed guides, handles */
    panel(8, 92, 128, 92);
    {
        const D2D1_POINT_2F p[] = {pt(18, 174), pt(42, 106), pt(66, 134), pt(98, 134), pt(126, 174)};
        for (int pass = 0; pass < 2; ++pass)
        {
            factory->CreatePathGeometry(&g);
            g->Open(&sink);
            sink->BeginFigure(p[0], pass ? D2D1_FIGURE_BEGIN_HOLLOW : D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLines(p + 1, 4);
            sink->EndFigure(pass ? D2D1_FIGURE_END_OPEN : D2D1_FIGURE_END_CLOSED);
            note("envelope", sink->Close());
            if (pass) rt->DrawGeometry(g, color(0x4cc2ff), 2.0f, round);
            else rt->FillGeometry(g, color(0x27485c));
            sink->Release(); g->Release();
        }
        rt->DrawLine(pt(42.5f, 100), pt(42.5f, 178), color(0x7d879b), 1.0f, dash);
        rt->DrawLine(pt(14, 134.5f), pt(130, 134.5f), color(0x7d879b), 1.0f, dash);
        for (int i = 1; i < 4; ++i)
        {
            rt->FillEllipse(D2D1::Ellipse(p[i], 4.0f, 4.0f), color(0xffffff));
            rt->DrawEllipse(D2D1::Ellipse(p[i], 4.0f, 4.0f), color(0x4cc2ff), 1.5f);
        }
    }

    /* filter curve: Bezier path with a translucent gradient below it */
    panel(144, 92, 128, 92);
    {
        D2D1_GRADIENT_STOP stops[2] = {{0.0f, D2D1::ColorF(0xffb454, 0.65f)}, {1.0f, D2D1::ColorF(0xffb454, 0.0f)}};
        ID2D1LinearGradientBrush *fill = gradient(pt(0, 104), pt(0, 178), stops, 2, D2D1_EXTEND_MODE_CLAMP);
        for (int pass = 0; pass < 2; ++pass)
        {
            factory->CreatePathGeometry(&g);
            g->Open(&sink);
            sink->BeginFigure(pt(150, 148), pass ? D2D1_FIGURE_BEGIN_HOLLOW : D2D1_FIGURE_BEGIN_FILLED);
            sink->AddBezier(D2D1::BezierSegment(pt(180, 148), pt(196, 146), pt(206, 122)));
            sink->AddBezier(D2D1::BezierSegment(pt(214, 100), pt(222, 100), pt(230, 126)));
            sink->AddBezier(D2D1::BezierSegment(pt(238, 154), pt(248, 172), pt(266, 178)));
            if (!pass) sink->AddLine(pt(150, 178));
            sink->EndFigure(pass ? D2D1_FIGURE_END_OPEN : D2D1_FIGURE_END_CLOSED);
            note("curve", sink->Close());
            if (pass) rt->DrawGeometry(g, color(0xffb454), 2.0f, round);
            else if (fill) rt->FillGeometry(g, fill);
            sink->Release(); g->Release();
        }
        if (fill) fill->Release();
    }

    /* level meter and a striped bar: gradients with hard and repeated stops */
    panel(8, 192, 264, 40);
    {
        D2D1_GRADIENT_STOP meter[4] = {{0.0f, rgb(0x2fbf71)}, {0.6f, rgb(0xd9d64a)}, {0.85f, rgb(0xff8b3d)}, {1.0f, rgb(0xff4655)}};
        D2D1_GRADIENT_STOP stripe[4] = {{0.0f, rgb(0x4cc2ff)}, {0.5f, rgb(0x4cc2ff)}, {0.5f, rgb(0x27485c)}, {1.0f, rgb(0x27485c)}};
        ID2D1LinearGradientBrush *a = gradient(pt(18, 0), pt(262, 0), meter, 4, D2D1_EXTEND_MODE_CLAMP);
        ID2D1LinearGradientBrush *b = gradient(pt(18, 214), pt(26, 222), stripe, 4, D2D1_EXTEND_MODE_WRAP);
        if (a) { rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(18, 200, 262, 208), 4, 4), a); a->Release(); }
        if (b) { rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(18, 215, 262, 223), 4, 4), b); b->Release(); }
    }
    round->Release();
    dash->Release();
    return 0;
}

static IDWriteFontFace *face;

static void line(const WCHAR *s, float x, float y, float size, unsigned int c)
{
    UINT32 cp[128]; UINT16 glyphs[128]; float advances[128]; DWRITE_GLYPH_METRICS m[128]; DWRITE_FONT_METRICS fm;
    UINT32 n = (UINT32)wcslen(s);
    DWRITE_GLYPH_RUN run = {};
    for (UINT32 i = 0; i < n; ++i) cp[i] = s[i];
    face->GetGlyphIndices(cp, n, glyphs);
    face->GetDesignGlyphMetrics(glyphs, n, m, FALSE);
    face->GetMetrics(&fm);
    for (UINT32 i = 0; i < n; ++i) advances[i] = m[i].advanceWidth * size / fm.designUnitsPerEm;
    run.fontFace = face; run.fontEmSize = size; run.glyphCount = n; run.glyphIndices = glyphs; run.glyphAdvances = advances;
    rt->DrawGlyphRun(pt(x, y), &run, color(c), DWRITE_MEASURING_MODE_NATURAL);
}

static int draw_text(const char *font)
{
    IDWriteFactory *dwrite = NULL;
    IDWriteFontFile *file = NULL;
    IDWriteRenderingParams *params = NULL;
    WCHAR path[MAX_PATH];

    MultiByteToWideChar(CP_ACP, 0, font, -1, path, MAX_PATH);
    CHECK(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&dwrite));
    CHECK(dwrite->CreateFontFileReference(path, NULL, &file));
    CHECK(dwrite->CreateFontFace(DWRITE_FONT_FACE_TYPE_TRUETYPE, 1, &file, 0, DWRITE_FONT_SIMULATIONS_NONE, &face));
    CHECK(dwrite->CreateRenderingParams(&params));
    printf("gamma %.2f contrast %.2f cleartype %.2f geometry %d mode %d\n", params->GetGamma(), params->GetEnhancedContrast(),
            params->GetClearTypeLevel(), params->GetPixelGeometry(), params->GetRenderingMode());

    static const struct { float y; unsigned int back, ink, dim, accent; } block[] =
    {
        {0, 0x1b1f27, 0xe6e9ef, 0x98a1b3, 0x4cc2ff},
        {120, 0xf4f5f7, 0x1b1f27, 0x5c6577, 0x0b63a5},
    };
    for (int i = 0; i < 2; ++i)
    {
        float y = block[i].y;
        rt->FillRectangle(D2D1::RectF(0, y, 280, y + 120), color(block[i].back));
        line(L"Filter Envelope", 12, y + 24, 16, block[i].ink);
        line(L"Cutoff 1.24 kHz    Resonance 38 %", 12, y + 45, 13, block[i].ink);
        line(L"Attack 12 ms   Decay 340 ms   Sustain -6.0 dB", 12, y + 64, 11, block[i].ink);
        line(L"Warm Analog Pad - modulated by LFO 2 and velocity", 12, y + 82, 11, block[i].dim);
        line(L"Init  Save  Compare  Undo", 12, y + 104, 12, block[i].accent);
    }
    return 0;
}

int main(int argc, char **argv)
{
    const UINT W = 280, H = 240;
    IWICImagingFactory *wic = NULL;
    IWICBitmap *bitmap = NULL;
    static BYTE pixels[280 * 240 * 4];
    bool text = argc == 4 && !strcmp(argv[1], "text");
    HRESULT hr;

    if (!text && !(argc >= 3 && !strcmp(argv[1], "shapes"))) { fprintf(stderr, "render.exe shapes out.ppm | text out.ppm font.ttf\n"); return 2; }
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    CHECK(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), NULL, (void **)&factory));
    CHECK(CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, (void **)&wic));
    CHECK(wic->CreateBitmap(W, H, GUID_WICPixelFormat32bppBGR, WICBitmapCacheOnLoad, &bitmap));
    CHECK(factory->CreateWicBitmapRenderTarget(bitmap, D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f), &rt));
    CHECK(rt->CreateSolidColorBrush(rgb(0xffffff), &brush));
    printf("antialias mode %d, text antialias mode %d\n", rt->GetAntialiasMode(), rt->GetTextAntialiasMode());

    rt->BeginDraw();
    rt->Clear(rgb(0x171a21));
    if (text ? draw_text(argv[3]) : draw_shapes()) return 1;
    hr = rt->EndDraw();
    note("EndDraw", hr);

    CHECK(bitmap->CopyPixels(NULL, W * 4, sizeof(pixels), pixels));
    FILE *f = fopen(argv[2], "wb");
    if (!f) return 1;
    fprintf(f, "P6\n%u %u\n255\n", W, H);
    for (UINT i = 0; i < W * H; ++i) { BYTE p[3] = {pixels[i * 4 + 2], pixels[i * 4 + 1], pixels[i * 4]}; fwrite(p, 1, 3, f); }
    fclose(f);
    printf("%s written, %d failure(s)\n", argv[2], failures);
    return 0;
}
