#include "ui.h"

#include <dwmapi.h>
#include <math.h>

#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "dwmapi.lib")

// Named here so the project still builds with SDKs older than Windows 11's.
#define UI_DWMWA_USE_IMMERSIVE_DARK_MODE        20
#define UI_DWMWA_USE_IMMERSIVE_DARK_MODE_LEGACY 19
#define UI_DWMWA_CAPTION_COLOR                  35
#define UI_DWMWA_COLOR_DEFAULT                  0xFFFFFFFF

static const UiPalette g_palettes[] = {
    {   // UI_THEME_LIGHT
        .window = RGB(243, 243, 243), .card = RGB(255, 255, 255), .divider = RGB(228, 228, 228),
        .hover = RGB(244, 244, 244), .pressed = RGB(235, 235, 235),
        .field = RGB(255, 255, 255), .outline = RGB(138, 138, 138),
        .text = RGB(27, 27, 27), .textSecondary = RGB(92, 92, 92), .textDisabled = RGB(160, 160, 160),
        .accent = RGB(0, 120, 106), .accentHover = RGB(0, 134, 118), .accentPressed = RGB(0, 98, 86),
        .onAccent = RGB(255, 255, 255)
    },
    {   // UI_THEME_DARK
        .window = RGB(30, 31, 36), .card = RGB(42, 44, 50), .divider = RGB(58, 60, 68),
        .hover = RGB(52, 55, 62), .pressed = RGB(47, 49, 56),
        .field = RGB(30, 31, 36), .outline = RGB(134, 138, 148),
        .text = RGB(242, 244, 248), .textSecondary = RGB(178, 182, 191), .textDisabled = RGB(117, 120, 129),
        .accent = RGB(47, 196, 174), .accentHover = RGB(76, 209, 189), .accentPressed = RGB(38, 166, 148),
        .onAccent = RGB(5, 30, 26)
    },
    {   // UI_THEME_OLED: pure black surfaces, separated by hairlines instead of lighter fills
        .window = RGB(0, 0, 0), .card = RGB(0, 0, 0), .divider = RGB(44, 44, 44),
        .hover = RGB(22, 22, 22), .pressed = RGB(14, 14, 14),
        .field = RGB(0, 0, 0), .outline = RGB(112, 112, 112),
        .text = RGB(240, 240, 240), .textSecondary = RGB(163, 163, 163), .textDisabled = RGB(100, 100, 100),
        .accent = RGB(0, 200, 170), .accentHover = RGB(40, 214, 187), .accentPressed = RGB(0, 168, 143),
        .onAccent = RGB(0, 28, 24)
    }
};

int UiIsHighContrast(void) {
    HIGHCONTRASTW hc = {0};
    hc.cbSize = sizeof(hc);
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

int UiIsDarkTheme(int theme) {
    return theme == UI_THEME_DARK || theme == UI_THEME_OLED;
}

void UiLoadPalette(int theme, UiPalette* palette) {
    if (!UiIsHighContrast()) {
        if (theme < UI_THEME_LIGHT || theme > UI_THEME_MAX) theme = UI_THEME_LIGHT;
        *palette = g_palettes[theme];
        return;
    }

    // The user's contrast theme wins over the app theme.
    COLORREF window = GetSysColor(COLOR_WINDOW);
    COLORREF text = GetSysColor(COLOR_WINDOWTEXT);
    COLORREF highlight = GetSysColor(COLOR_HIGHLIGHT);

    palette->window = palette->card = palette->hover = palette->pressed = palette->field = window;
    palette->divider = palette->outline = palette->text = palette->textSecondary = text;
    palette->textDisabled = GetSysColor(COLOR_GRAYTEXT);
    palette->accent = palette->accentHover = palette->accentPressed = highlight;
    palette->onAccent = GetSysColor(COLOR_HIGHLIGHTTEXT);
}

int UiBeginCanvas(UiCanvas* canvas, HDC target, const RECT* rect) {
    canvas->rect = *rect;
    canvas->buffer = BeginBufferedPaint(target, rect, BPBF_TOPDOWNDIB, NULL, &canvas->hdc);
    if (!canvas->buffer) return 0;

    if (FAILED(GetBufferedPaintBits(canvas->buffer, &canvas->pixels, &canvas->stride))) {
        EndBufferedPaint(canvas->buffer, FALSE);
        canvas->buffer = NULL;
        return 0;
    }
    return 1;
}

void UiEndCanvas(UiCanvas* canvas) {
    if (canvas->buffer) {
        EndBufferedPaint(canvas->buffer, TRUE);
        canvas->buffer = NULL;
    }
}

void UiFillRect(UiCanvas* canvas, const RECT* rect, COLORREF color) {
    SetDCBrushColor(canvas->hdc, color);
    FillRect(canvas->hdc, rect, (HBRUSH)GetStockObject(DC_BRUSH));
}

static BYTE BlendChannel(float from, float to, float amount) {
    return (BYTE)(from + (to - from) * amount + 0.5f);
}

static void BlendPixel(RGBQUAD* pixel, COLORREF color, float coverage) {
    pixel->rgbRed = BlendChannel(pixel->rgbRed, GetRValue(color), coverage);
    pixel->rgbGreen = BlendChannel(pixel->rgbGreen, GetGValue(color), coverage);
    pixel->rgbBlue = BlendChannel(pixel->rgbBlue, GetBValue(color), coverage);
}

static float CoverageFromDistance(float distance) {
    float coverage = 0.5f - distance;
    return coverage < 0.0f ? 0.0f : (coverage > 1.0f ? 1.0f : coverage);
}

// GDI's RoundRect is not anti-aliased, so shade each pixel by its distance to the shape's edge.
void UiRoundRect(UiCanvas* canvas, const RECT* rect, int radius, COLORREF fill, COLORREF border, int borderWidth) {
    RECT clipped;
    if (!IntersectRect(&clipped, rect, &canvas->rect)) return;

    float halfWidth = (rect->right - rect->left) / 2.0f;
    float halfHeight = (rect->bottom - rect->top) / 2.0f;
    float centerX = rect->left + halfWidth;
    float centerY = rect->top + halfHeight;
    float r = min((float)radius, min(halfWidth, halfHeight));

    GdiFlush();  // Finish batched GDI drawing before touching the pixels directly

    for (int y = clipped.top; y < clipped.bottom; y++) {
        RGBQUAD* row = canvas->pixels + (size_t)(y - canvas->rect.top) * canvas->stride - canvas->rect.left;
        float dy = fabsf(y + 0.5f - centerY) - (halfHeight - r);

        for (int x = clipped.left; x < clipped.right; x++) {
            float dx = fabsf(x + 0.5f - centerX) - (halfWidth - r);
            float distance = (dx > 0.0f && dy > 0.0f) ? sqrtf(dx * dx + dy * dy) - r : max(dx, dy) - r;

            float outer = CoverageFromDistance(distance);
            if (outer <= 0.0f) continue;

            if (fill != border) {
                BlendPixel(&row[x], border, outer);
                outer = CoverageFromDistance(distance + borderWidth);
            }
            BlendPixel(&row[x], fill, outer);
        }
    }
}

void UiDrawText(HDC hdc, HFONT font, COLORREF color, const WCHAR* text, int length, const RECT* rect, UINT format) {
    RECT textRect = *rect;
    HGDIOBJ oldFont = SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, color);
    DrawTextW(hdc, text, length, &textRect, format);
    SelectObject(hdc, oldFont);
}

void UiApplyTitleBarTheme(HWND hWnd, int theme, const UiPalette* palette) {
    int highContrast = UiIsHighContrast();

    BOOL useDark = !highContrast && UiIsDarkTheme(theme);
    if (FAILED(DwmSetWindowAttribute(hWnd, UI_DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark)))) {
        DwmSetWindowAttribute(hWnd, UI_DWMWA_USE_IMMERSIVE_DARK_MODE_LEGACY, &useDark, sizeof(useDark));
    }

    // Windows 11 only: blend the title bar into the window. Fails harmlessly on Windows 10.
    COLORREF caption = highContrast ? UI_DWMWA_COLOR_DEFAULT : palette->window;
    DwmSetWindowAttribute(hWnd, UI_DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
}

// Windows has no documented way to give native popup menus and scroll bars a dark theme. These uxtheme
// ordinals have been stable since Windows 10 1903 (build 18362); on anything older the menu stays light.
void UiApplyMenuTheme(int theme) {
    enum { APP_MODE_FORCE_DARK = 2, APP_MODE_FORCE_LIGHT = 3 };
    typedef int (WINAPI *PFN_SetPreferredAppMode)(int);
    typedef void (WINAPI *PFN_FlushMenuThemes)(void);
    typedef LONG (WINAPI *PFN_RtlGetVersion)(OSVERSIONINFOW*);

    static PFN_SetPreferredAppMode setPreferredAppMode = NULL;
    static PFN_FlushMenuThemes flushMenuThemes = NULL;
    static int resolved = 0;

    if (!resolved) {
        resolved = 1;

        OSVERSIONINFOW version = {0};
        version.dwOSVersionInfoSize = sizeof(version);
        PFN_RtlGetVersion rtlGetVersion =
            (PFN_RtlGetVersion)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
        HMODULE uxtheme = GetModuleHandleW(L"uxtheme.dll");

        if (uxtheme && rtlGetVersion && rtlGetVersion(&version) == 0 && version.dwBuildNumber >= 18362) {
            setPreferredAppMode = (PFN_SetPreferredAppMode)GetProcAddress(uxtheme, MAKEINTRESOURCEA(135));
            flushMenuThemes = (PFN_FlushMenuThemes)GetProcAddress(uxtheme, MAKEINTRESOURCEA(136));
        }
    }

    if (setPreferredAppMode && flushMenuThemes) {
        setPreferredAppMode(UiIsDarkTheme(theme) ? APP_MODE_FORCE_DARK : APP_MODE_FORCE_LIGHT);
        flushMenuThemes();
    }
}

HBITMAP UiCreateGlyphBitmap(WCHAR glyph, int size, COLORREF color) {
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    RGBQUAD* pixels = NULL;
    HBITMAP bitmap = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, (void**)&pixels, NULL, 0);
    if (!bitmap) return NULL;

    HDC hdc = CreateCompatibleDC(NULL);
    HFONT font = CreateFontW(-size, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                             DEFAULT_PITCH | FF_DONTCARE, UI_GLYPH_FONT);
    HGDIOBJ oldBitmap = SelectObject(hdc, bitmap);

    // Draw white on black, then use the grayscale result as the alpha channel.
    RECT rect = {0, 0, size, size};
    UiDrawText(hdc, font, RGB(255, 255, 255), &glyph, 1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    GdiFlush();

    for (int i = 0; i < size * size; i++) {
        BYTE alpha = pixels[i].rgbGreen;
        pixels[i].rgbRed = (BYTE)(GetRValue(color) * alpha / 255);
        pixels[i].rgbGreen = (BYTE)(GetGValue(color) * alpha / 255);
        pixels[i].rgbBlue = (BYTE)(GetBValue(color) * alpha / 255);
        pixels[i].rgbReserved = alpha;
    }

    SelectObject(hdc, oldBitmap);
    DeleteObject(font);
    DeleteDC(hdc);
    return bitmap;
}
