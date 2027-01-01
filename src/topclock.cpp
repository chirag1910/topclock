// TopClock: a notch at the top of the primary screen showing time, date and battery.
// Plain Win32 + Direct2D. Event driven: when nothing changes, nothing runs.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <dwmapi.h>
#include <math.h>
#include <stdio.h>
#include "glass.h"

namespace {

// ---------------------------------------------------------------- design (DIPs)
const float H = 32.0f;            // notch height
const float EAR = 10.0f;          // concave flare into the screen edge
const float RADIUS = 15.0f;       // bottom corners
const float BLUR_RADIUS = 8.0f;   // bottom corners when Windows draws them (Acrylic)
const float PAD = 18.0f;          // side padding
const float GAP = 22.0f;          // between the three groups
const float BAR_W = 72.0f;        // hidden sliver
const float BAR_H = 5.0f;
const float MARGIN = 24.0f;       // window room for shadow and spring overshoot

enum Theme { SOLID, MICA, ACRYLIC, GLASS, THEME_COUNT };
const wchar_t* const THEME_NAMES[THEME_COUNT] = { L"Solid", L"Mica", L"Acrylic", L"Glass" };

const UINT WM_ANIMATE = WM_APP + 1;
const UINT_PTR TIMER_MINUTE = 1, TIMER_RECHECK = 2, TIMER_GLASS = 3;
const int CMD_HIDE = 1, CMD_QUIT = 2, CMD_THEME = 10, CMD_PART = 20;
enum Part { TIME, DATE, BATTERY, PART_COUNT };
const wchar_t* const PART_NAMES[PART_COUNT] = { L"Time", L"Date", L"Battery" };
const wchar_t* const PART_KEYS[PART_COUNT] = { L"time", L"date", L"battery" };
const wchar_t* const MAIN_CLASS = L"TopClockWindow";
const wchar_t* const BACK_CLASS = L"TopClockBackdrop";

struct Spring {
    float value = 0, target = 0, velocity = 0;
    bool settled() const { return value == target && velocity == 0; }
    void step(float dt) {
        const float stiffness = 320.0f, damping = 28.0f; // a touch of overshoot
        for (int i = 0; i < 4; ++i) {
            float h = dt / 4;
            velocity += (stiffness * (target - value) - damping * velocity) * h;
            value += velocity * h;
        }
        if (fabsf(target - value) < 0.001f && fabsf(velocity) < 0.01f) { value = target; velocity = 0; }
    }
};

HWND g_main, g_back;
Theme g_theme = SOLID;
bool g_show[PART_COUNT] = { true, true, true };
Spring g_tuck;   // 0 = full notch, 1 = sliver
Spring g_away;   // 0 = on screen, 1 = slid up out of sight (full screen)
bool g_animating = false;
LARGE_INTEGER g_last, g_freq;
float g_scale = 1.0f;
RECT g_monitor;
float g_width = 300;          // notch body width, from the text
float g_winW, g_winH;         // window size in DIPs
int g_pxW, g_pxH, g_pxX;

wchar_t g_time[64], g_date[64], g_percent[8];
int g_battery = -1;           // -1: this PC has no battery
bool g_plugged = false;

ID2D1Factory* g_d2d;
IDWriteFactory* g_dwrite;
IWICImagingFactory* g_wic;
ID2D1DCRenderTarget* g_rt;
IDWriteTextFormat *g_fontTime, *g_fontSmall;
ID2D1Bitmap* g_wallpaper;     // blurred slice of the desktop, for Mica
HDC g_dc;
Glass g_glass;
int g_still = 0;              // glass frames since the backdrop last changed
HBITMAP g_dib;
HWINEVENTHOOK g_moveHook;

template <class T> void release(T*& p) { if (p) { p->Release(); p = nullptr; } }

D2D1_COLOR_F rgba(unsigned rgb, float a = 1.0f) { return D2D1::ColorF(rgb, a); }

// ---------------------------------------------------------------- settings
void settingsPath(wchar_t* out) {
    wchar_t base[MAX_PATH] = L".";
    SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, base);
    swprintf(out, MAX_PATH, L"%ls\\TopClock", base);
    CreateDirectoryW(out, nullptr);
    wcscat(out, L"\\settings.ini");
}

void loadSettings() {
    wchar_t path[MAX_PATH];
    settingsPath(path);
    int theme = GetPrivateProfileIntW(L"topclock", L"theme", SOLID, path);
    g_theme = theme >= 0 && theme < THEME_COUNT ? (Theme)theme : SOLID;
    for (int i = 0; i < PART_COUNT; ++i) g_show[i] = GetPrivateProfileIntW(L"topclock", PART_KEYS[i], 1, path) != 0;
    g_tuck.value = g_tuck.target =GetPrivateProfileIntW(L"topclock", L"hidden", 0, path) ? 1.0f : 0.0f;
}

void saveSettings() {
    wchar_t path[MAX_PATH], number[8];
    settingsPath(path);
    swprintf(number, 8, L"%d", (int)g_theme);
    WritePrivateProfileStringW(L"topclock", L"theme", number, path);
    for (int i = 0; i < PART_COUNT; ++i)
        WritePrivateProfileStringW(L"topclock", PART_KEYS[i], g_show[i] ? L"1" : L"0", path);
    WritePrivateProfileStringW(L"topclock", L"hidden", g_tuck.target > 0.5f ? L"1" : L"0", path);
}

// ---------------------------------------------------------------- data
float textWidth(const wchar_t* text, IDWriteTextFormat* format) {
    IDWriteTextLayout* layout = nullptr;
    DWRITE_TEXT_METRICS m = {};
    if (SUCCEEDED(g_dwrite->CreateTextLayout(text, (UINT32)wcslen(text), format, 1000, H, &layout))) {
        layout->GetMetrics(&m);
        layout->Release();
    }
    return ceilf(m.width);
}

float batteryWidth() { return g_battery < 0 ? 0 : 25.0f + 7.0f + textWidth(g_percent, g_fontSmall); }

// Where each visible part starts, relative to the notch centre, and how wide the notch body must be.
struct Places { float x[PART_COUNT], w[PART_COUNT], body; bool on[PART_COUNT]; };

Places placeParts() {
    Places p = {};
    p.w[TIME] = textWidth(g_time, g_fontTime);
    p.w[DATE] = textWidth(g_date, g_fontSmall);
    p.w[BATTERY] = batteryWidth();
    int count = 0;
    float total = 0;
    for (int i = 0; i < PART_COUNT; ++i) {
        p.on[i] = g_show[i] && p.w[i] > 0;
        if (p.on[i]) { total += p.w[i] + (count ? GAP : 0); ++count; }
    }
    if (count == PART_COUNT) { // date dead centre, equal room on both sides
        float side = fmaxf(p.w[TIME], p.w[BATTERY]), half = p.w[DATE] / 2 + GAP + side;
        p.x[TIME] = -half;
        p.x[DATE] = -p.w[DATE] / 2;
        p.x[BATTERY] = half - p.w[BATTERY];
        total = half * 2;
    } else {
        float x = -total / 2;
        for (int i = 0; i < PART_COUNT; ++i)
            if (p.on[i]) { p.x[i] = x; x += p.w[i] + GAP; }
    }
    p.body = fmaxf(110.0f, ceilf(total + PAD * 2)); // stays big enough to right-click when empty
    return p;
}

// Returns true when the notch has to be repainted.
bool refreshData() {
    wchar_t time[64] = L"", date[64] = L"";
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, time, 64);
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, nullptr, nullptr, date, 64, nullptr);

    SYSTEM_POWER_STATUS power = {};
    int battery = -1;
    bool plugged = false;
    if (GetSystemPowerStatus(&power) && !(power.BatteryFlag & 128) && power.BatteryLifePercent <= 100) {
        battery = power.BatteryLifePercent;
        plugged = power.ACLineStatus == 1;
    }
    if (!wcscmp(time, g_time) && !wcscmp(date, g_date) && battery == g_battery && plugged == g_plugged) return false;
    wcscpy(g_time, time);
    wcscpy(g_date, date);
    g_battery = battery;
    g_plugged = plugged;
    swprintf(g_percent, 8, L"%d%%", battery);
    return true;
}

void armMinuteTimer() {
    SYSTEMTIME now;
    GetLocalTime(&now);
    UINT ms = (60 - now.wSecond) * 1000 - now.wMilliseconds + 30;
    SetTimer(g_main, TIMER_MINUTE, ms, nullptr);
}

// ---------------------------------------------------------------- Glass
bool glassShown() { return g_theme == GLASS && g_tuck.value < 0.5f && g_away.value < 0.98f; }

// Glass reads the screen behind the notch, so the notch has to leave itself out of that reading. Windows only offers
// this as "leave me out of all captures", screenshots included.
void applyCaptureMode() {
    SetWindowDisplayAffinity(g_main, g_theme == GLASS ? 0x11 /* WDA_EXCLUDEFROMCAPTURE */ : 0);
    if (g_theme == GLASS) SetTimer(g_main, TIMER_GLASS, 33, nullptr);
    else KillTimer(g_main, TIMER_GLASS);
    g_still = 0;
}

bool captureBehind() { return g_glass.capture(g_pxX, g_monitor.top, g_pxW, g_pxH); }

// ---------------------------------------------------------------- Mica
// Mica is the wallpaper, heavily blurred and tinted. Downscaling to a few pixels and stretching back is the blur.
void loadWallpaper() {
    release(g_wallpaper);
    if (g_theme != MICA || !g_rt) return;
    wchar_t path[MAX_PATH] = L"";
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0);
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapScaler* small = nullptr;
    IWICBitmapClipper* slice = nullptr;
    IWICBitmapScaler* blur = nullptr;
    IWICFormatConverter* converted = nullptr;
    if (path[0] &&
        SUCCEEDED(g_wic->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(decoder->GetFrame(0, &frame))) {
        UINT w = 0, h = 0;
        frame->GetSize(&w, &h);
        float mw = (float)(g_monitor.right - g_monitor.left), mh = (float)(g_monitor.bottom - g_monitor.top);
        if (w && h) {
            // as "Fill" lays it out: cover the monitor, centred
            float k = fmaxf(mw / w, mh / h);
            UINT sw = (UINT)ceilf(w * k), sh = (UINT)ceilf(h * k);
            int cw = g_pxW < (int)sw ? g_pxW : (int)sw, ch = g_pxH < (int)sh ? g_pxH : (int)sh;
            WICRect rect = { (int)(sw - cw) / 2, (int)((sh - mh) / 2 > 0 ? (sh - mh) / 2 : 0), cw, ch };
            g_wic->CreateBitmapScaler(&small);
            g_wic->CreateBitmapClipper(&slice);
            g_wic->CreateBitmapScaler(&blur);
            g_wic->CreateFormatConverter(&converted);
            if (SUCCEEDED(small->Initialize(frame, sw, sh, WICBitmapInterpolationModeFant)) &&
                SUCCEEDED(slice->Initialize(small, &rect)) &&
                SUCCEEDED(blur->Initialize(slice, 12, 3, WICBitmapInterpolationModeFant)) &&
                SUCCEEDED(converted->Initialize(blur, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                                WICBitmapPaletteTypeCustom))) {
                g_rt->CreateBitmapFromWicBitmap(converted, nullptr, &g_wallpaper);
            }
        }
    }
    release(converted);
    release(blur);
    release(slice);
    release(small);
    release(frame);
    release(decoder);
}

// ---------------------------------------------------------------- live blur (Acrylic, Glass)
struct AccentPolicy { int state, flags; unsigned color; int animation; };
struct CompositionData { int attribute; void* data; SIZE_T size; };

void applyBackdrop() {
    bool live = g_theme == ACRYLIC;
    typedef BOOL(WINAPI * SetAttribute)(HWND, CompositionData*);
    auto set = (SetAttribute)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute");
    if (set) {
        // colour is AABBGGRR; state 4 = acrylic blur behind, 0 = off
        // only Acrylic uses the system blur; Glass is drawn by glass.h
        AccentPolicy accent = { live ? 4 : 0, 2, 0x99201a18u, 0 };
        CompositionData data = { 19, &accent, sizeof accent };
        set(g_back, &data);
    }
    if (!live) ShowWindow(g_back, SW_HIDE);
}

// ---------------------------------------------------------------- geometry
struct Notch { float x, y, w, h, ear, radius; };

Notch notchNow() {
    float t = g_tuck.value, shown = fmaxf(0.0f, fminf(1.0f, t));
    Notch n;
    n.w = g_width + (BAR_W - g_width) * t;
    n.h = fmaxf(BAR_H, H + (BAR_H - H) * t);
    n.ear = fminf(EAR + (3.0f - EAR) * shown, n.h * 0.5f);
    n.radius = fminf(g_theme == ACRYLIC ? BLUR_RADIUS : RADIUS, n.h - n.ear);
    n.x = (g_winW - n.w) / 2;
    n.y = -(H + MARGIN) * g_away.value;
    return n;
}

ID2D1PathGeometry* notchPath(const Notch& n) {
    ID2D1PathGeometry* path = nullptr;
    ID2D1GeometrySink* s = nullptr;
    if (FAILED(g_d2d->CreatePathGeometry(&path)) || FAILED(path->Open(&s))) return path;
    const float k = 0.5523f; // circle as a Bezier
    float l = n.x, r = n.x + n.w, t = n.y, b = n.y + n.h, e = n.ear, c = n.radius;
    auto bezier = [&](float x1, float y1, float x2, float y2, float x3, float y3) {
        s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), D2D1::Point2F(x3, y3)));
    };
    // starts 4 DIPs above the screen edge so the rim stroke never shows along the top
    s->BeginFigure(D2D1::Point2F(l - e, t - 4), D2D1_FIGURE_BEGIN_FILLED);
    s->AddLine(D2D1::Point2F(l - e, t));
    bezier(l - e + e * k, t, l, t + e - e * k, l, t + e);
    s->AddLine(D2D1::Point2F(l, b - c));
    bezier(l, b - c + c * k, l + c - c * k, b, l + c, b);
    s->AddLine(D2D1::Point2F(r - c, b));
    bezier(r - c + c * k, b, r, b - c + c * k, r, b - c);
    s->AddLine(D2D1::Point2F(r, t + e));
    bezier(r, t + e - e * k, r + e - e * k, t, r + e, t);
    s->AddLine(D2D1::Point2F(r + e, t - 4));
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    s->Release();
    return path;
}

// Windows will not clip its blur to a custom shape, but it does round a window's corners. So the blur window covers the
// notch body only and starts above the screen edge, which leaves just its two rounded bottom corners in view.
void placeBackdrop(const Notch& n) {
    int left = g_pxX + (int)lroundf(n.x * g_scale), right = g_pxX + (int)lroundf((n.x + n.w) * g_scale);
    int top = g_monitor.top - (int)lroundf(12 * g_scale), bottom = g_monitor.top + (int)lroundf((n.y + n.h) * g_scale);
    SetWindowPos(g_back, g_main, left, top, right - left, bottom - top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// ---------------------------------------------------------------- drawing
void drawText(const wchar_t* text, IDWriteTextFormat* format, float x, float w, float y, ID2D1SolidColorBrush* brush) {
    if (g_theme == GLASS) {
        D2D1_COLOR_F colour = brush->GetColor();
        brush->SetColor(rgba(0x000000, 0.45f));
        g_rt->DrawText(text, (UINT32)wcslen(text), format, D2D1::RectF(x, y + 1, x + w + 2, y + H + 1), brush);
        brush->SetColor(colour);
    }
    g_rt->DrawText(text, (UINT32)wcslen(text), format, D2D1::RectF(x, y, x + w + 2, y + H), brush);
}

void drawBattery(float x, float y, ID2D1SolidColorBrush* brush) {
    float top = y + H / 2 - 6, level = g_battery / 100.0f;
    brush->SetColor(rgba(0xffffff, 0.45f));
    g_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 0.5f, top + 0.5f, x + 22.5f, top + 11.5f), 3.5f, 3.5f), brush, 1.0f);
    g_rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 23.5f, top + 4, x + 25, top + 8), 0.8f, 0.8f), brush);
    brush->SetColor(rgba(g_plugged ? 0x30d158 : g_battery <= 20 ? 0xff453a : 0xffffff, 0.95f));
    g_rt->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(x + 2, top + 2, x + 2 + fmaxf(2.0f, 19.0f * level), top + 10), 2, 2), brush);

    if (g_plugged) { // charging bolt, outlined so it reads over any fill level
        ID2D1PathGeometry* path = nullptr;
        ID2D1GeometrySink* s = nullptr;
        if (SUCCEEDED(g_d2d->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&s))) {
            float cx = x + 11.5f, cy = top + 6;
            s->BeginFigure(D2D1::Point2F(cx + 1.6f, cy - 6), D2D1_FIGURE_BEGIN_FILLED);
            const D2D1_POINT_2F pts[] = { { cx - 4, cy + 1 }, { cx - 0.4f, cy + 1 }, { cx - 1.6f, cy + 6 },
                                          { cx + 4, cy - 1 }, { cx + 0.4f, cy - 1 } };
            s->AddLines(pts, 5);
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            s->Close();
            s->Release();
            brush->SetColor(rgba(0x000000, 0.75f));
            g_rt->DrawGeometry(path, brush, 2.0f);
            brush->SetColor(rgba(0xffffff));
            g_rt->FillGeometry(path, brush);
        }
        release(path);
    }
}

void render() {
    Notch n = notchNow();
    ID2D1PathGeometry* path = notchPath(n);
    if (!path) return;
    bool live = g_theme == ACRYLIC;
    bool blurred = live && g_tuck.value < 0.5f && n.y + n.h > 6; // the sliver is too thin to blur

    RECT all = { 0, 0, g_pxW, g_pxH };
    g_rt->BindDC(g_dc, &all);
    g_rt->BeginDraw();
    g_rt->SetTransform(D2D1::Matrix3x2F::Identity());
    g_rt->Clear(rgba(0, 0));
    g_rt->SetTransform(D2D1::Matrix3x2F::Scale(g_scale, g_scale));
    g_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    ID2D1SolidColorBrush* brush = nullptr;
    g_rt->CreateSolidColorBrush(rgba(0), &brush);

    // soft shadow: widening strokes, outside the notch only
    ID2D1PathGeometry* outside = nullptr;
    ID2D1GeometrySink* s = nullptr;
    if (SUCCEEDED(g_d2d->CreatePathGeometry(&outside)) && SUCCEEDED(outside->Open(&s))) {
        ID2D1RectangleGeometry* bounds = nullptr;
        g_d2d->CreateRectangleGeometry(D2D1::RectF(0, 0, g_winW, g_winH), &bounds);
        bounds->CombineWithGeometry(path, D2D1_COMBINE_MODE_EXCLUDE, nullptr, 0.1f, s);
        s->Close();
        s->Release();
        bounds->Release();
        ID2D1Layer* layer = nullptr;
        g_rt->CreateLayer(&layer);
        g_rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), outside), layer);
        for (int i = 1; i <= 7; ++i) {
            brush->SetColor(rgba(0x000000, 0.035f));
            g_rt->DrawGeometry(path, brush, i * 2.0f);
        }
        g_rt->PopLayer();
        release(layer);
    }
    release(outside);

    if (glassShown()) {
        Outline outline = { n.x * g_scale, (n.x + n.w) * g_scale, n.y * g_scale, (n.y + n.h) * g_scale,
                            n.ear * g_scale, n.radius * g_scale };
        g_glass.shade(outline, g_scale);
        ID2D1Bitmap* material = nullptr;
        g_rt->CreateBitmap(D2D1::SizeU(g_pxW, g_pxH), g_glass.pixels.data(), g_pxW * 4,
                           D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                           &material);
        if (material)
            g_rt->DrawBitmap(material, D2D1::RectF(0, 0, g_pxW / g_scale, g_pxH / g_scale), 1.0f,
                             D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        release(material);
    } else if (g_theme == SOLID || (g_theme == MICA && !g_wallpaper)) {
        brush->SetColor(rgba(g_theme == MICA ? 0x202020 : 0x000000));
        g_rt->FillGeometry(path, brush);
    } else if (g_theme == MICA) {
        ID2D1BitmapBrush* wall = nullptr;
        D2D1_SIZE_U px = g_wallpaper->GetPixelSize();
        g_rt->CreateBitmapBrush(g_wallpaper, &wall);
        wall->SetTransform(D2D1::Matrix3x2F::Scale(g_winW / px.width, g_winH / px.height));
        wall->SetExtendModeX(D2D1_EXTEND_MODE_CLAMP);
        wall->SetExtendModeY(D2D1_EXTEND_MODE_CLAMP);
        g_rt->FillGeometry(path, wall);
        wall->Release();
        brush->SetColor(rgba(0x1c1c1e, 0.74f));
        g_rt->FillGeometry(path, brush);
    } else if (!blurred) {
        brush->SetColor(rgba(g_theme == GLASS ? 0x2a2d33 : 0x1c1d21, 0.92f)); // sliver, or sliding away
        g_rt->FillGeometry(path, brush);
    } else {
        // the ears lie outside the blur window, so tint them to match it
        brush->SetColor(rgba(0x18191d, 0.85f));
        const D2D1_RECT_F ears[] = { D2D1::RectF(0, 0, n.x, g_winH), D2D1::RectF(n.x + n.w, 0, g_winW, g_winH) };
        for (const D2D1_RECT_F& ear : ears) {
            g_rt->PushAxisAlignedClip(ear, D2D1_ANTIALIAS_MODE_ALIASED);
            g_rt->FillGeometry(path, brush);
            g_rt->PopAxisAlignedClip();
        }
        // the blur window supplies the material; this is the light falling on it
        D2D1_GRADIENT_STOP stops[] = { { 0.0f, rgba(0xffffff, 0.0f) },
                                       { 1.0f, rgba(0xffffff, 0.05f) } };
        ID2D1GradientStopCollection* collection = nullptr;
        ID2D1LinearGradientBrush* sheen = nullptr;
        g_rt->CreateGradientStopCollection(stops, 2, &collection);
        g_rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, n.y), D2D1::Point2F(0, n.y + n.h)), collection, &sheen);
        g_rt->FillGeometry(path, sheen);
        release(sheen);
        release(collection);
    }
    // the hidden sliver is lifted to a soft grey so it can be found on a black background
    float sliver = fmaxf(0.0f, fminf(1.0f, g_tuck.value));
    if (sliver > 0) {
        brush->SetColor(rgba(0xffffff, 0.38f * sliver * sliver));
        g_rt->FillGeometry(path, brush);
    }
    // hairline rim
    brush->SetColor(rgba(0xffffff, glassShown() ? 0.0f : live ? 0.20f : g_theme == MICA ? 0.12f : 0.09f));
    g_rt->DrawGeometry(path, brush, 1.0f);

    // content fades out early in the shrink and back in late in the growth
    float alpha = fmaxf(0.0f, fminf(1.0f, 1.0f - g_tuck.value * 2.2f));
    if (alpha > 0) {
        ID2D1Layer* layer = nullptr;
        g_rt->CreateLayer(&layer);
        g_rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), path, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                              D2D1::IdentityMatrix(), alpha), layer);
        float cx = g_winW / 2, y = n.y;
        Places p = placeParts();
        if (p.on[TIME]) {
            brush->SetColor(rgba(0xffffff, 0.98f));
            drawText(g_time, g_fontTime, cx + p.x[TIME], p.w[TIME], y, brush);
        }
        if (p.on[DATE]) {
            brush->SetColor(rgba(0xffffff, g_theme == SOLID ? 0.62f : 0.76f));
            drawText(g_date, g_fontSmall, cx + p.x[DATE], p.w[DATE], y, brush);
        }
        if (p.on[BATTERY]) {
            float x = cx + p.x[BATTERY], number = textWidth(g_percent, g_fontSmall);
            brush->SetColor(rgba(0xffffff, 0.9f));
            drawText(g_percent, g_fontSmall, x + p.w[BATTERY] - number, number, y, brush);
            drawBattery(x, y, brush);
        }
        g_rt->PopLayer();
        release(layer);
    }
    release(brush);
    g_rt->EndDraw();

    if (blurred) placeBackdrop(n);
    else if (IsWindowVisible(g_back)) ShowWindow(g_back, SW_HIDE);
    path->Release();

    POINT at = { g_pxX, g_monitor.top }, zero = { 0, 0 };
    SIZE size = { g_pxW, g_pxH };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_main, nullptr, &at, &size, g_dc, &zero, 0, &blend, ULW_ALPHA);
}

// ---------------------------------------------------------------- layout
void relayout(bool force) {
    POINT origin = { 0, 0 };
    HMONITOR monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info = { sizeof info };
    GetMonitorInfoW(monitor, &info);
    g_monitor = info.rcMonitor;

    float scale = GetDpiForWindow(g_main) / 96.0f;
    float width = placeParts().body;
    g_width = width;
    float winW = width + 2 * (EAR + MARGIN), winH = H + MARGIN;
    int pxW = (int)ceilf(winW * scale), pxH = (int)ceilf(winH * scale);
    int pxX = (g_monitor.left + g_monitor.right - pxW) / 2;
    if (!force && pxW == g_pxW && pxH == g_pxH && pxX == g_pxX && scale == g_scale) return;

    g_scale = scale;
    g_winW = pxW / scale;
    g_winH = pxH / scale;
    g_pxW = pxW;
    g_pxH = pxH;
    g_pxX = pxX;
    if (g_dib) DeleteObject(g_dib);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof bmi.bmiHeader;
    bmi.bmiHeader.biWidth = pxW;
    bmi.bmiHeader.biHeight = -pxH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    g_dib = CreateDIBSection(g_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    SelectObject(g_dc, g_dib);
    g_glass.resize(pxW, pxH);
    loadWallpaper();
}

void update(bool force = false) {
    relayout(force);
    render();
}

// ---------------------------------------------------------------- animation
void animate() {
    if (g_animating) return;
    g_animating = true;
    QueryPerformanceCounter(&g_last);
    PostMessageW(g_main, WM_ANIMATE, 0, 0);
}

void animationFrame() {
    DwmFlush(); // one frame per screen refresh
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    float dt = fminf(0.034f, (float)(now.QuadPart - g_last.QuadPart) / g_freq.QuadPart);
    g_last = now;
    g_tuck.step(dt);
    g_away.step(dt);
    if (glassShown()) captureBehind();
    render();
    if (g_tuck.settled() && g_away.settled()) g_animating = false;
    else PostMessageW(g_main, WM_ANIMATE, 0, 0);
}

// ---------------------------------------------------------------- full screen
bool foregroundIsFullScreen() {
    HWND w = GetForegroundWindow();
    if (!w || w == g_main || w == g_back || w == GetShellWindow() || !IsWindowVisible(w) || IsIconic(w)) return false;
    wchar_t cls[64] = L"";
    GetClassNameW(w, cls, 64);
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd") ||
        !wcscmp(cls, L"XamlExplorerHostIslandWindow")) return false;
    // maximized windows with a title bar are not full screen
    if (IsZoomed(w) && (GetWindowLongW(w, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return false;
    RECT r;
    GetWindowRect(w, &r);
    return r.left <= g_monitor.left && r.top <= g_monitor.top && r.right >= g_monitor.right && r.bottom >= g_monitor.bottom;
}

void raise() {
    SetWindowPos(g_main, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void checkFullScreen() {
    float target = foregroundIsFullScreen() ? 1.0f : 0.0f;
    if (target != g_away.target) {
        g_away.target = target;
        animate();
    }
}

void CALLBACK onWinEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG, DWORD, DWORD) {
    if (object != OBJID_WINDOW || !window) return;
    if (event == EVENT_OBJECT_LOCATIONCHANGE) {
        if (window == GetForegroundWindow()) checkFullScreen();
        return;
    }
    // Watch moves only in the process now in front, so mouse movement elsewhere never wakes us.
    if (g_moveHook) UnhookWinEvent(g_moveHook);
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    g_moveHook = pid && pid != GetCurrentProcessId()
        ? SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, onWinEvent, pid, 0,
                          WINEVENT_OUTOFCONTEXT)
        : nullptr;
    checkFullScreen();
    SetTimer(g_main, TIMER_RECHECK, 400, nullptr); // some apps resize just after taking focus
    raise();
}

// ---------------------------------------------------------------- menu
void showMenu() {
    HMENU menu = CreatePopupMenu(), themes = CreatePopupMenu(), parts = CreatePopupMenu();
    for (int i = 0; i < PART_COUNT; ++i)
        AppendMenuW(parts, MF_STRING | (g_show[i] ? MF_CHECKED : 0) | (i == BATTERY && g_battery < 0 ? MF_GRAYED : 0),
                    CMD_PART + i, PART_NAMES[i]);
    for (int i = 0; i < THEME_COUNT; ++i) AppendMenuW(themes, MF_STRING, CMD_THEME + i, THEME_NAMES[i]);
    CheckMenuRadioItem(themes, CMD_THEME, CMD_THEME + THEME_COUNT - 1, CMD_THEME + g_theme, MF_BYCOMMAND);
    AppendMenuW(menu, MF_STRING, CMD_HIDE, g_tuck.target > 0.5f ? L"Show" : L"Hide");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)parts, L"Display");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)themes, L"Theme");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_QUIT, L"Quit TopClock");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(g_main);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_CENTERALIGN, p.x, p.y, 0, g_main, nullptr);
    PostMessageW(g_main, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (cmd == CMD_QUIT) DestroyWindow(g_main);
    else if (cmd == CMD_HIDE) {
        g_tuck.target = g_tuck.target > 0.5f ? 0.0f : 1.0f;
        saveSettings();
        animate();
    } else if (cmd >= CMD_PART && cmd < CMD_PART + PART_COUNT) {
        g_show[cmd - CMD_PART] = !g_show[cmd - CMD_PART];
        saveSettings();
        update();
    } else if (cmd >= CMD_THEME && cmd < CMD_THEME + THEME_COUNT) {
        g_theme = (Theme)(cmd - CMD_THEME);
        saveSettings();
        applyBackdrop();
        applyCaptureMode();
        if (glassShown()) captureBehind();
        loadWallpaper();
        render();
    }
}

// ---------------------------------------------------------------- windows
LRESULT CALLBACK backProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_RBUTTONUP) { showMenu(); return 0; }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(w, msg, wp, lp);
}

LRESULT CALLBACK mainProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ANIMATE: animationFrame(); return 0;
    case WM_RBUTTONUP: showMenu(); return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_TIMER:
        if (wp == TIMER_GLASS) {
            if (!glassShown() || g_animating) return 0;
            if (captureBehind()) {
                if (g_still >= 30) SetTimer(w, TIMER_GLASS, 33, nullptr);
                g_still = 0;
                render();
            } else if (++g_still == 30) {
                SetTimer(w, TIMER_GLASS, 150, nullptr); // nothing is moving behind: look less often
            }
        } else if (wp == TIMER_MINUTE) {
            armMinuteTimer();
            if (refreshData()) update();
            checkFullScreen();
            raise();
        } else {
            KillTimer(w, TIMER_RECHECK);
            checkFullScreen();
        }
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMRESUMEAUTOMATIC) armMinuteTimer();
        if (refreshData()) update();
        return TRUE;
    case WM_TIMECHANGE:
        armMinuteTimer();
        if (refreshData()) update();
        return 0;
    case WM_SETTINGCHANGE: // time/date format or wallpaper
        refreshData();
        update(true);
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        update(true);
        checkFullScreen();
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

void darkMenus() { // uxtheme ordinal 135: SetPreferredAppMode(ForceDark)
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    typedef int(WINAPI * SetMode)(int);
    auto set = (SetMode)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    if (set) set(2);
}

IDWriteTextFormat* font(float size, DWRITE_FONT_WEIGHT weight) {
    IDWriteTextFormat* f = nullptr;
    g_dwrite->CreateTextFormat(L"Segoe UI Variable Text", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                               DWRITE_FONT_STRETCH_NORMAL, size, L"", &f);
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    return f;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR args, int) {
    if (wcsstr(args, L"--quit")) { // used by the installer and uninstaller
        HWND running = FindWindowW(MAIN_CLASS, nullptr);
        if (running) SendMessageW(running, WM_CLOSE, 0, 0);
        return 0;
    }
    CreateMutexW(nullptr, TRUE, L"Local\\TopClock");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, (void**)&g_d2d)) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&g_dwrite)) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory1, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
                                (void**)&g_wic)))
        return 1;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, // a strip this small needs no GPU device, and stays light
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (FAILED(g_d2d->CreateDCRenderTarget(&props, &g_rt))) return 1;
    g_fontTime = font(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    g_fontSmall = font(12.5f, DWRITE_FONT_WEIGHT_MEDIUM);
    g_dc = CreateCompatibleDC(nullptr);
    QueryPerformanceFrequency(&g_freq);

    loadSettings();
    darkMenus();

    WNDCLASSW wc = {};
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.lpfnWndProc = mainProc;
    wc.lpszClassName = MAIN_CLASS;
    RegisterClassW(&wc);
    wc.lpfnWndProc = backProc;
    wc.lpszClassName = BACK_CLASS;
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassW(&wc);

    const DWORD ex = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    g_back = CreateWindowExW(ex, BACK_CLASS, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
    int corners = 2;                   // DWMWA_WINDOW_CORNER_PREFERENCE: round
    COLORREF border = 0xFFFFFFFE;      // DWMWA_BORDER_COLOR: none, the notch draws its own rim
    DwmSetWindowAttribute(g_back, 33, &corners, sizeof corners);
    DwmSetWindowAttribute(g_back, 34, &border, sizeof border);
    // owned by the blur window, so it always stays above it
    g_main = CreateWindowExW(ex | WS_EX_LAYERED, MAIN_CLASS, L"TopClock", WS_POPUP, 0, 0, 1, 1, g_back, nullptr, instance,
                             nullptr);
    if (!g_main) return 1;

    refreshData();
    applyBackdrop();
    relayout(true);
    applyCaptureMode();
    if (glassShown()) captureBehind();
    onWinEvent(nullptr, EVENT_SYSTEM_FOREGROUND, g_main, OBJID_WINDOW, 0, 0, 0);
    // start above the screen edge and drop in
    float away = g_away.target;
    g_away.value = 1;
    g_away.target = away;
    render();
    ShowWindow(g_main, SW_SHOWNOACTIVATE);
    animate();

    armMinuteTimer();
    RegisterPowerSettingNotification(g_main, &GUID_BATTERY_PERCENTAGE_REMAINING, DEVICE_NOTIFY_WINDOW_HANDLE);
    RegisterPowerSettingNotification(g_main, &GUID_ACDC_POWER_SOURCE, DEVICE_NOTIFY_WINDOW_HANDLE);
    SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, onWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    SetWinEventHook(EVENT_SYSTEM_MINIMIZEEND, EVENT_SYSTEM_MINIMIZEEND, nullptr, onWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT);

    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1); // give start-up pages back
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
