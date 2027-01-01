#ifndef OLED_AEGIS_UI_H
#define OLED_AEGIS_UI_H

// Theme palettes and small GDI drawing helpers shared by the settings window and tray menu.
// Nothing in here knows about app state or configuration.

#include <windows.h>
#include <uxtheme.h>

// UI themes (values are persisted in the config file as uiTheme)
#define UI_THEME_LIGHT  0
#define UI_THEME_DARK   1
#define UI_THEME_OLED   2
#define UI_THEME_MAX    UI_THEME_OLED

// Segoe MDL2 Assets code points (the font ships with Windows 10 and 11)
#define UI_GLYPH_FONT         L"Segoe MDL2 Assets"
#define UI_GLYPH_CHEVRON_UP   L'\xE70E'
#define UI_GLYPH_CHEVRON_DOWN L'\xE70D'
#define UI_GLYPH_CLOSE        L'\xE711'
#define UI_GLYPH_SETTINGS     L'\xE713'
#define UI_GLYPH_POWER        L'\xE7E8'

typedef struct {
    COLORREF window;        // Window background
    COLORREF card;          // Grouped settings surface
    COLORREF divider;       // Card border and row separators
    COLORREF hover;
    COLORREF pressed;
    COLORREF field;         // Text field background
    COLORREF outline;       // Borders that identify a control (3:1 against its surroundings)
    COLORREF text;
    COLORREF textSecondary;
    COLORREF textDisabled;
    COLORREF accent;
    COLORREF accentHover;
    COLORREF accentPressed;
    COLORREF onAccent;      // Text and marks drawn on top of accent
} UiPalette;

// Double-buffered drawing surface with direct pixel access for anti-aliased shapes.
typedef struct {
    HPAINTBUFFER buffer;
    HDC hdc;
    RECT rect;
    RGBQUAD* pixels;
    int stride;             // In pixels
} UiCanvas;

int UiIsHighContrast(void);
int UiIsDarkTheme(int theme);
void UiLoadPalette(int theme, UiPalette* palette);

int UiBeginCanvas(UiCanvas* canvas, HDC target, const RECT* rect);
void UiEndCanvas(UiCanvas* canvas);
void UiFillRect(UiCanvas* canvas, const RECT* rect, COLORREF color);
// Pass the same color for fill and border to draw a borderless shape.
void UiRoundRect(UiCanvas* canvas, const RECT* rect, int radius, COLORREF fill, COLORREF border, int borderWidth);
void UiDrawText(HDC hdc, HFONT font, COLORREF color, const WCHAR* text, int length, const RECT* rect, UINT format);

// Title bar and menu theming. Both degrade to the standard light look when unsupported.
void UiApplyTitleBarTheme(HWND hWnd, int theme, const UiPalette* palette);
void UiApplyMenuTheme(int theme);

// Creates a premultiplied 32-bit bitmap of one glyph for MENUITEMINFO.hbmpItem. Caller deletes it.
HBITMAP UiCreateGlyphBitmap(WCHAR glyph, int size, COLORREF color);

#endif
