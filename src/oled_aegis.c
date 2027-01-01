#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <time.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <commctrl.h>
#include <powerbase.h>
#include <psapi.h>
#include <dwmapi.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include "version.h"
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "dwmapi.lib")

const IID IID_IMMDeviceEnumerator = {
    0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}
};
const CLSID CLSID_MMDeviceEnumerator = {
    0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}
};
const IID IID_IAudioSessionManager2 = {
    0x77aa99a0, 0x1bd6, 0x484f, {0x8b, 0xc7, 0x2c, 0x65, 0x4c, 0x9a, 0x9b, 0x6f}
};
const IID IID_IAudioMeterInformation = {
    0xc02216f6, 0x8c67, 0x4b5b, {0x9d, 0x00, 0xd0, 0x08, 0xe7, 0x3e, 0x00, 0x64}
};

#define APP_NAME L"OLED Aegis"
#define WM_TRAYICON (WM_USER + 1)
#define TIMER_IDLE_CHECK 1
#define TIMER_TRAY_ACTIVATION_SETTLE 2
#define TIMER_DISPLAY_OFF 3
#define DEFAULT_IDLE_TIMEOUT 300
#define MAX_LOG_SIZE_BYTES (1 * 1024 * 1024)  // 1 MB log file size limit
#define MANUAL_ACTIVATION_COOLDOWN_MS 2500
#define MAX_MONITOR_COUNT 16

// Resource IDs (must match oled_aegis.rc)
#define IDI_ICON_ACTIVE   101
#define IDI_ICON_INACTIVE 102

// Settings dialog control IDs
#define IDC_TIMEOUT_EDIT        1001
#define IDC_MEDIA_CHECK         1002
#define IDC_DEBUG_CHECK         1003
#define IDC_STARTUP_CHECK       1004
#define IDC_APPLY_BTN           1005
#define IDC_CONFIG_BTN          1006
#define IDC_CLOSE_BTN           1007
#define IDC_INTERVAL_EDIT       1008
#define IDC_PERMONITOR_CHECK    1009
#define IDC_PIXELSHIFT_EDIT     1010
#define IDC_TWITCH_MEDIA_CHECK  1011
#define IDC_THEME_COMBO         1012
#define IDC_MONITOR_BASE        2000  // Monitor checkboxes: IDC_MONITOR_BASE + index

// Tray context menu command IDs
#define IDM_SETTINGS            1
#define IDM_EXIT                2
#define IDM_DISPLAY_OFF         3

// Timing constants
#define INPUT_IGNORE_DELAY_MS       500     // Delay after screen saver window creation to ignore input
#define IDLE_ACTIVITY_THRESHOLD_MS  1000    // Time threshold to consider user active (1 second)
#define IDLE_DEACTIVATE_THRESHOLD_MS 2000   // Time threshold to deactivate screen saver after input
#define IDLE_DEACTIVATE_THRESHOLD_SEC 2     // Time threshold in seconds (for per-monitor mode)
#define SHELL_CLOSE_DELAY_MS        250     // Delay after sending Escape to close shell windows
#define SHELL_CLOSE_MAX_ATTEMPTS    2       // Maximum attempts to close shell windows
#define MIN_MEDIA_WINDOW_AREA       10000   // Ignore tiny windows when mapping media to monitors
#define MIN_MEDIA_WINDOW_OVERLAP_RATIO 0.10 // Ignore thin window-border overlap onto adjacent monitors
#define MEDIA_DETECTION_CACHE_MS    2000    // Cache media-window scans to keep timer work light
#define AUDIO_ACTIVE_PEAK_THRESHOLD 0.0001f // Ignore paused/silent sessions that remain "active"
#define TOPMOST_REFRESH_INTERVAL_MS 5000    // Reassert topmost occasionally, not every timer tick
#define TRAY_ACTIVATION_SETTLE_MS   150     // Let Explorer finish a tray click before reasserting topmost
#define DISPLAY_OFF_DELAY_MS        1000    // Let the menu click finish so its own input does not wake the displays
#define CURSOR_COUNTER_MAX_ATTEMPTS 16      // Safety bound when normalizing ShowCursor's counter

// Check interval bounds (milliseconds)
#define MIN_CHECK_INTERVAL_MS   250
#define MAX_CHECK_INTERVAL_MS   10000

// Idle timeout bounds (seconds)
#define MIN_IDLE_TIMEOUT_SEC    5
#define MAX_IDLE_TIMEOUT_SEC    3600

// Pixel shift compensation bounds (pixels)
#define MIN_PIXEL_SHIFT_COMPENSATION    0
#define MAX_PIXEL_SHIFT_COMPENSATION    1024

// Settings UI themes
#define UI_THEME_LIGHT  0
#define UI_THEME_DARK   1
#define UI_THEME_OLED   2
#define UI_THEME_MAX    UI_THEME_OLED

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#define DWMWA_USE_IMMERSIVE_DARK_MODE_LEGACY 19

// Device name prefix for display devices (e.g., "\\.\DISPLAY1")
#define DEVICE_NAME_PREFIX      "\\\\.\\"
#define DEVICE_NAME_PREFIX_LEN  4

static char g_logFilePath[MAX_PATH];
static FILE* g_logFile = NULL;
static char g_appDataPath[MAX_PATH];
static int g_appDataPathInitialized = 0;

void ApplySettings(HWND hWnd);
LRESULT CALLBACK SettingsDialogProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam);
void ShowScreenSaver(int isManual);
void ShowScreenSaverOnMonitor(int monitorIndex, int isManual);
void HideScreenSaver();
void HideScreenSaverOnMonitor(int monitorIndex);
int IsAnyMonitorActive();
void EnsureScreenSaverTopmost();
void FinishScreenSaverActivation(const char* reason);
void UpdateTrayIcon(int active);
void LogMessage(const char* format, ...);
int FindMonitorByDeviceName(const char* deviceName);
int FindMonitorByDevicePath(const char* devicePath);
int FindPrimaryMonitorIndex();
int IsAnyMonitorEnabled();
int GetProcessNameFromHwnd(HWND hWnd, char* buffer, int bufferSize);
int UpdateMediaMonitorStates(int mediaOnMonitor[MAX_MONITOR_COUNT]);

typedef struct {
    HMONITOR hMonitor;
    RECT rect;
    int monitorIndex;
    char deviceName[CCHDEVICENAME];     // GDI device name (e.g., \\.\DISPLAY1)
    char displayName[128];              // UI display name (friendly name + resolution)
    char friendlyName[64];              // EDID friendly name (e.g., "LG OLED48C1")
    char monitorDevicePath[256];        // Persistent device path for config matching
    int isPrimary;
    int width;
    int height;
} MonitorInfo;

typedef struct {
    time_t lastInputTime;
    int screenSaverActive;
    int enabled;
    HWND hScreenSaverWnd;
} MonitorState;

typedef struct {
    int strongMediaOnMonitor[MAX_MONITOR_COUNT];
    int weakMediaOnMonitor[MAX_MONITOR_COUNT];
    int strongWindowCount;
    int weakWindowCount;
    int ignoredTwitchWindowCount;
} MediaWindowEnumContext;

typedef struct {
    int idleTimeout;
    int checkInterval;
    int mediaDetectionEnabled;
    int monitorsEnabled[MAX_MONITOR_COUNT];
    int monitorCount;
    int startupEnabled;
    int debugMode;
    int perMonitorInputDetection;
    int pixelShiftCompensation;
    int allowScreenSaverDuringTwitchMedia;
    int uiTheme;
} Config;

typedef struct {
    COLORREF background;
    COLORREF controlBackground;
    COLORREF text;
    COLORREF disabledText;
    COLORREF buttonBackground;
    COLORREF buttonHot;
    COLORREF buttonPressed;
    COLORREF border;
    COLORREF focus;
} SettingsThemeColors;

typedef struct {
    HWND hWnd;
    Config config;
    NOTIFYICONDATAA nid;
    int screenSaverActive;
    int isShuttingDown;
    int cursorHidden;
    int trayMenuActive;
    int trayIconActive;
    DWORD manualActivationTime;
    int isManualActivation;
    int displaysOff;
    HPOWERNOTIFY hDisplayStateNotify;
} AppState;

static AppState g_app;
static HANDLE g_hInstanceMutex = NULL;  // Single-instance mutex (kept for app lifetime)

static UINT g_settingsDpi = 96;
static HBRUSH g_blackBrush = NULL;
static HWND g_hSettingsDialog = NULL;
static HFONT g_hSettingsFont = NULL;
static HICON g_hIconActive = NULL;
static HICON g_hIconInactive = NULL;
static HWND g_hTooltipControl = NULL;
static HBRUSH g_hSettingsBackgroundBrush = NULL;
static HBRUSH g_hSettingsControlBrush = NULL;
static SettingsThemeColors g_settingsColors = {0};
static int g_settingsBrushTheme = -1;
static int g_monitorCount = 0;
static int g_currentMonitorIndex = 0;
static MonitorInfo g_monitors[MAX_MONITOR_COUNT];
static MonitorState g_monitorStates[MAX_MONITOR_COUNT];

int ClampInt(int value, int minValue, int maxValue) {
    if (value < minValue) return minValue;
    if (value > maxValue) return maxValue;
    return value;
}

void ClampConfigValues() {
    g_app.config.idleTimeout = ClampInt(g_app.config.idleTimeout, MIN_IDLE_TIMEOUT_SEC, MAX_IDLE_TIMEOUT_SEC);
    g_app.config.checkInterval = ClampInt(g_app.config.checkInterval, MIN_CHECK_INTERVAL_MS, MAX_CHECK_INTERVAL_MS);
    g_app.config.pixelShiftCompensation = ClampInt(
        g_app.config.pixelShiftCompensation,
        MIN_PIXEL_SHIFT_COMPENSATION,
        MAX_PIXEL_SHIFT_COMPENSATION
    );

    g_app.config.mediaDetectionEnabled = g_app.config.mediaDetectionEnabled ? 1 : 0;
    g_app.config.startupEnabled = g_app.config.startupEnabled ? 1 : 0;
    g_app.config.debugMode = g_app.config.debugMode ? 1 : 0;
    g_app.config.perMonitorInputDetection = g_app.config.perMonitorInputDetection ? 1 : 0;
    g_app.config.allowScreenSaverDuringTwitchMedia = g_app.config.allowScreenSaverDuringTwitchMedia ? 1 : 0;
    g_app.config.uiTheme = ClampInt(g_app.config.uiTheme, UI_THEME_LIGHT, UI_THEME_MAX);
}

int IsAppUiActive() {
    return g_app.trayMenuActive || g_hSettingsDialog != NULL;
}

int IsDarkSettingsTheme() {
    return g_app.config.uiTheme == UI_THEME_DARK || g_app.config.uiTheme == UI_THEME_OLED;
}

const char* GetUiThemeName(int theme) {
    switch (theme) {
        case UI_THEME_DARK:
            return "Dark";
        case UI_THEME_OLED:
            return "OLED";
        case UI_THEME_LIGHT:
        default:
            return "Light";
    }
}

void DeleteSettingsThemeBrushes() {
    if (g_hSettingsBackgroundBrush) {
        DeleteObject(g_hSettingsBackgroundBrush);
        g_hSettingsBackgroundBrush = NULL;
    }

    if (g_hSettingsControlBrush) {
        DeleteObject(g_hSettingsControlBrush);
        g_hSettingsControlBrush = NULL;
    }

    g_settingsBrushTheme = -1;
}

void UpdateSettingsThemeResources() {
    int theme = g_app.config.uiTheme;
    if (g_settingsBrushTheme == theme) {
        return;
    }

    DeleteSettingsThemeBrushes();

    if (theme == UI_THEME_OLED) {
        g_settingsColors.background = RGB(0, 0, 0);
        g_settingsColors.controlBackground = RGB(8, 8, 8);
        g_settingsColors.text = RGB(246, 248, 250);
        g_settingsColors.disabledText = RGB(112, 112, 112);
        g_settingsColors.buttonBackground = RGB(14, 14, 14);
        g_settingsColors.buttonHot = RGB(26, 32, 30);
        g_settingsColors.buttonPressed = RGB(6, 28, 24);
        g_settingsColors.border = RGB(64, 64, 64);
        g_settingsColors.focus = RGB(0, 200, 170);
    } else if (theme == UI_THEME_DARK) {
        g_settingsColors.background = RGB(30, 31, 36);
        g_settingsColors.controlBackground = RGB(42, 44, 50);
        g_settingsColors.text = RGB(242, 244, 248);
        g_settingsColors.disabledText = RGB(135, 139, 148);
        g_settingsColors.buttonBackground = RGB(48, 51, 58);
        g_settingsColors.buttonHot = RGB(58, 64, 72);
        g_settingsColors.buttonPressed = RGB(36, 47, 54);
        g_settingsColors.border = RGB(86, 91, 102);
        g_settingsColors.focus = RGB(59, 189, 214);
    } else {
        g_settingsColors.background = GetSysColor(COLOR_WINDOW);
        g_settingsColors.controlBackground = GetSysColor(COLOR_WINDOW);
        g_settingsColors.text = GetSysColor(COLOR_WINDOWTEXT);
        g_settingsColors.disabledText = GetSysColor(COLOR_GRAYTEXT);
        g_settingsColors.buttonBackground = GetSysColor(COLOR_BTNFACE);
        g_settingsColors.buttonHot = GetSysColor(COLOR_BTNHIGHLIGHT);
        g_settingsColors.buttonPressed = GetSysColor(COLOR_BTNSHADOW);
        g_settingsColors.border = GetSysColor(COLOR_BTNSHADOW);
        g_settingsColors.focus = GetSysColor(COLOR_HIGHLIGHT);
    }

    if (IsDarkSettingsTheme()) {
        g_hSettingsBackgroundBrush = CreateSolidBrush(g_settingsColors.background);
        g_hSettingsControlBrush = CreateSolidBrush(g_settingsColors.controlBackground);
    }

    g_settingsBrushTheme = theme;
}

void ApplySettingsTitleBarTheme(HWND hWnd) {
    if (!hWnd) return;

    BOOL useDark = IsDarkSettingsTheme() ? TRUE : FALSE;
    HRESULT hr = DwmSetWindowAttribute(
        hWnd,
        DWMWA_USE_IMMERSIVE_DARK_MODE,
        &useDark,
        sizeof(useDark)
    );

    if (FAILED(hr)) {
        DwmSetWindowAttribute(
            hWnd,
            DWMWA_USE_IMMERSIVE_DARK_MODE_LEGACY,
            &useDark,
            sizeof(useDark)
        );
    }
}

void RefreshSettingsDialogTheme(HWND hWnd) {
    if (!hWnd) return;

    UpdateSettingsThemeResources();
    ApplySettingsTitleBarTheme(hWnd);
    RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void DrawSettingsButton(const DRAWITEMSTRUCT* drawItem) {
    if (!drawItem) return;

    UpdateSettingsThemeResources();

    int isDisabled = (drawItem->itemState & ODS_DISABLED) != 0;
    int isPressed = (drawItem->itemState & ODS_SELECTED) != 0;
    int isHot = (drawItem->itemState & ODS_HOTLIGHT) != 0;
    int hasFocus = (drawItem->itemState & ODS_FOCUS) != 0;

    COLORREF background = g_settingsColors.buttonBackground;
    if (isPressed) {
        background = g_settingsColors.buttonPressed;
    } else if (isHot) {
        background = g_settingsColors.buttonHot;
    }

    HBRUSH backgroundBrush = CreateSolidBrush(background);
    FillRect(drawItem->hDC, &drawItem->rcItem, backgroundBrush);
    DeleteObject(backgroundBrush);

    HBRUSH borderBrush = CreateSolidBrush(hasFocus ? g_settingsColors.focus : g_settingsColors.border);
    FrameRect(drawItem->hDC, &drawItem->rcItem, borderBrush);
    DeleteObject(borderBrush);

    char text[128];
    GetWindowTextA(drawItem->hwndItem, text, sizeof(text));

    RECT textRect = drawItem->rcItem;
    if (isPressed) {
        OffsetRect(&textRect, 1, 1);
    }

    SetBkMode(drawItem->hDC, TRANSPARENT);
    SetTextColor(drawItem->hDC, isDisabled ? g_settingsColors.disabledText : g_settingsColors.text);
    DrawTextA(drawItem->hDC, text, -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

void EnsureCursorVisible(const char* reason) {
    int adjusted = 0;
    int count = 0;

    if (g_app.cursorHidden) {
        do {
            count = ShowCursor(TRUE);
            adjusted++;
        } while (count < 0 && adjusted < CURSOR_COUNTER_MAX_ATTEMPTS);

        g_app.cursorHidden = 0;
    } else {
        CURSORINFO cursorInfo = {0};
        cursorInfo.cbSize = sizeof(cursorInfo);
        if (GetCursorInfo(&cursorInfo) && (cursorInfo.flags & CURSOR_SHOWING) == 0) {
            do {
                count = ShowCursor(TRUE);
                adjusted++;
            } while (count < 0 && adjusted < CURSOR_COUNTER_MAX_ATTEMPTS);
        }
    }

    if (adjusted) {
        LogMessage("Cursor restored (%s, count=%d, adjustments=%d)",
                   reason ? reason : "unknown", count, adjusted);
    }
}

void HideCursorForScreenSaver(const char* reason) {
    if (IsAppUiActive()) {
        EnsureCursorVisible(reason ? reason : "app UI active");
        return;
    }

    if (!g_app.cursorHidden) {
        int count = ShowCursor(FALSE);
        g_app.cursorHidden = 1;
        LogMessage("Cursor hidden (%s, count=%d)", reason ? reason : "screen saver", count);
    }
}

int ScaleDPI(int value) {
    return MulDiv(value, g_settingsDpi, 96);
}

UINT GetDpiForWindowCompat(HWND hWnd) {
    // GetDpiForWindow requires Windows 10 1607+
    typedef UINT (WINAPI *PFN_GetDpiForWindow)(HWND);
    static PFN_GetDpiForWindow pfnGetDpiForWindow = NULL;
    static int checked = 0;

    if (!checked) {
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        if (hUser32) {
            pfnGetDpiForWindow = (PFN_GetDpiForWindow)GetProcAddress(hUser32, "GetDpiForWindow");
        }
        checked = 1;
    }

    if (pfnGetDpiForWindow && hWnd) {
        return pfnGetDpiForWindow(hWnd);
    }

    // Fallback for older Windows versions
    HDC hdc = GetDC(hWnd);
    UINT dpi = GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(hWnd, hdc);
    return dpi ? dpi : 96;
}

void GetAppDataPath(char* buffer, size_t bufferSize) {
    if (!g_appDataPathInitialized) {
        SHGetFolderPathA(NULL, CSIDL_APPDATA, NULL, 0, g_appDataPath);
        sprintf_s(g_appDataPath, sizeof(g_appDataPath), "%s\\OLED_Aegis", g_appDataPath);
        CreateDirectoryA(g_appDataPath, NULL);
        g_appDataPathInitialized = 1;
    }

    strncpy_s(buffer, bufferSize, g_appDataPath, _TRUNCATE);
}

void LoadTrayIcons() {
    HINSTANCE hInstance = GetModuleHandle(NULL);

    // Load icons from embedded resources
    g_hIconActive = LoadIcon(hInstance, MAKEINTRESOURCE(IDI_ICON_ACTIVE));
    g_hIconInactive = LoadIcon(hInstance, MAKEINTRESOURCE(IDI_ICON_INACTIVE));

    // Fall back to system icons if resource icons not found
    if (!g_hIconActive) {
        g_hIconActive = LoadIcon(NULL, IDI_APPLICATION);
    }
    if (!g_hIconInactive) {
        g_hIconInactive = LoadIcon(NULL, IDI_INFORMATION);
    }
}

void RotateLogFileIfNeeded() {
    if (!g_logFile) return;

    // Check current file size
    long pos = ftell(g_logFile);
    if (pos < 0 || pos < MAX_LOG_SIZE_BYTES) return;

    // Close current log file
    fclose(g_logFile);
    g_logFile = NULL;

    // Create path for old log file
    char oldLogPath[MAX_PATH];
    sprintf_s(oldLogPath, MAX_PATH, "%s.old", g_logFilePath);

    // Delete existing .old file and rename current to .old
    DeleteFileA(oldLogPath);
    MoveFileA(g_logFilePath, oldLogPath);

    // Reopen fresh log file
    g_logFile = fopen(g_logFilePath, "a");
    if (g_logFile) {
        time_t now = time(NULL);
        char timeStr[64];
        ctime_s(timeStr, sizeof(timeStr), &now);
        timeStr[24] = '\0';
        fprintf(g_logFile, "\n=== Log rotated at %s (previous log saved as .old) ===\n", timeStr);
        fflush(g_logFile);
    }
}

void LogMessage(const char* format, ...) {
    if (!g_app.config.debugMode) return;

    if (!g_logFile) {
        char appDataPath[MAX_PATH];
        GetAppDataPath(appDataPath, sizeof(appDataPath));
        sprintf_s(g_logFilePath, MAX_PATH, "%s\\oled_aegis_debug.log", appDataPath);

        g_logFile = fopen(g_logFilePath, "a");
        if (g_logFile) {
            time_t now = time(NULL);
            char timeStr[64];
            ctime_s(timeStr, sizeof(timeStr), &now);
            timeStr[24] = '\0';
            fprintf(g_logFile, "\n=== OLED Aegis Started at %s ===\n", timeStr);
            fflush(g_logFile);
        }
    }

    if (g_logFile) {
        // Check if log rotation is needed
        RotateLogFileIfNeeded();

        time_t now = time(NULL);
        char timeStr[64];
        ctime_s(timeStr, sizeof(timeStr), &now);
        timeStr[24] = '\0';

        va_list args;
        va_start(args, format);
        fprintf(g_logFile, "[%s] ", timeStr);
        vfprintf(g_logFile, format, args);
        fprintf(g_logFile, "\n");
        fflush(g_logFile);
        va_end(args);
    }
}

// Get monitor friendly name and device path using DisplayConfig API
// Returns 1 on success, 0 on failure
int GetMonitorIdentifiers(const char* gdiDeviceName,
                          char* friendlyName, int friendlyNameLen,
                          char* devicePath, int devicePathLen) {
    UINT32 pathCount = 0, modeCount = 0;
    int result = 0;

    if (friendlyName && friendlyNameLen > 0) friendlyName[0] = '\0';
    if (devicePath && devicePathLen > 0) devicePath[0] = '\0';

    LONG ret = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount);
    if (ret != ERROR_SUCCESS || pathCount == 0) {
        return 0;
    }

    DISPLAYCONFIG_PATH_INFO* paths = malloc(pathCount * sizeof(DISPLAYCONFIG_PATH_INFO));
    DISPLAYCONFIG_MODE_INFO* modes = malloc(modeCount * sizeof(DISPLAYCONFIG_MODE_INFO));
    if (!paths || !modes) {
        free(paths);
        free(modes);
        return 0;
    }

    ret = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths, &modeCount, modes, NULL);
    if (ret != ERROR_SUCCESS) {
        free(paths);
        free(modes);
        return 0;
    }

    // Convert GDI device name to wide string for comparison
    WCHAR gdiDeviceNameW[CCHDEVICENAME];
    MultiByteToWideChar(CP_ACP, 0, gdiDeviceName, -1, gdiDeviceNameW, CCHDEVICENAME);

    // Find matching path
    for (UINT32 i = 0; i < pathCount; i++) {
        // Get source device name (GDI device name like \\.\DISPLAY1)
        DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName = {0};
        sourceName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        sourceName.header.size = sizeof(sourceName);
        sourceName.header.adapterId = paths[i].sourceInfo.adapterId;
        sourceName.header.id = paths[i].sourceInfo.id;

        ret = DisplayConfigGetDeviceInfo(&sourceName.header);
        if (ret != ERROR_SUCCESS) {
            continue;
        }

        // Check if this source matches our GDI device name
        if (wcscmp(sourceName.viewGdiDeviceName, gdiDeviceNameW) != 0) {
            continue;
        }

        // Found matching source, now get target (monitor) info
        DISPLAYCONFIG_TARGET_DEVICE_NAME targetName = {0};
        targetName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        targetName.header.size = sizeof(targetName);
        targetName.header.adapterId = paths[i].targetInfo.adapterId;
        targetName.header.id = paths[i].targetInfo.id;

        ret = DisplayConfigGetDeviceInfo(&targetName.header);
        if (ret != ERROR_SUCCESS) {
            continue;
        }

        // Extract friendly name (if available from EDID)
        if (friendlyName && friendlyNameLen > 0) {
            if (targetName.flags.friendlyNameFromEdid) {
                WideCharToMultiByte(CP_UTF8, 0, targetName.monitorFriendlyDeviceName, -1,
                                   friendlyName, friendlyNameLen, NULL, NULL);
            } else {
                strncpy(friendlyName, "Unknown Monitor", friendlyNameLen - 1);
                friendlyName[friendlyNameLen - 1] = '\0';
            }
        }

        // Extract device path (persistent identifier)
        if (devicePath && devicePathLen > 0) {
            WideCharToMultiByte(CP_UTF8, 0, targetName.monitorDevicePath, -1,
                               devicePath, devicePathLen, NULL, NULL);
        }

        result = 1;
        break;
    }

    free(paths);
    free(modes);
    return result;
}

BOOL CALLBACK EnumMonitorCallback(HMONITOR hMonitor, HDC hdcMonitor, LPRECT lprcMonitor, LPARAM dwData) {
    MONITORINFOEXA mi;
    mi.cbSize = sizeof(MONITORINFOEXA);
    GetMonitorInfoA(hMonitor, (LPMONITORINFO)&mi);

    if (g_monitorCount < MAX_MONITOR_COUNT) {
        g_monitors[g_monitorCount].hMonitor = hMonitor;
        g_monitors[g_monitorCount].rect = *lprcMonitor;
        g_monitors[g_monitorCount].monitorIndex = g_monitorCount;
        g_monitors[g_monitorCount].isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;

        strncpy(g_monitors[g_monitorCount].deviceName, mi.szDevice, CCHDEVICENAME);
        g_monitors[g_monitorCount].deviceName[31] = '\0';

        DEVMODEA dm = {0};
        dm.dmSize = sizeof(DEVMODEA);
        if (EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) {
            g_monitors[g_monitorCount].width = dm.dmPelsWidth;
            g_monitors[g_monitorCount].height = dm.dmPelsHeight;
        } else {
            g_monitors[g_monitorCount].width = lprcMonitor->right - lprcMonitor->left;
            g_monitors[g_monitorCount].height = lprcMonitor->bottom - lprcMonitor->top;
        }

        // Get friendly name and device path using DisplayConfig API
        int gotIdentifiers = GetMonitorIdentifiers(
            mi.szDevice,
            g_monitors[g_monitorCount].friendlyName,
            sizeof(g_monitors[g_monitorCount].friendlyName),
            g_monitors[g_monitorCount].monitorDevicePath,
            sizeof(g_monitors[g_monitorCount].monitorDevicePath)
        );

        // Fallback: use GDI device name if DisplayConfig failed
        if (!gotIdentifiers || g_monitors[g_monitorCount].friendlyName[0] == '\0') {
            const char* fallbackName = mi.szDevice;
            if (strncmp(fallbackName, DEVICE_NAME_PREFIX, DEVICE_NAME_PREFIX_LEN) == 0) {
                fallbackName += DEVICE_NAME_PREFIX_LEN;
            }
            strncpy(g_monitors[g_monitorCount].friendlyName, fallbackName,
                    sizeof(g_monitors[g_monitorCount].friendlyName) - 1);
            g_monitors[g_monitorCount].friendlyName[sizeof(g_monitors[g_monitorCount].friendlyName) - 1] = '\0';
        }

        // Fallback: use GDI device name as device path if not available
        if (!gotIdentifiers || g_monitors[g_monitorCount].monitorDevicePath[0] == '\0') {
            strncpy(g_monitors[g_monitorCount].monitorDevicePath, mi.szDevice,
                    sizeof(g_monitors[g_monitorCount].monitorDevicePath) - 1);
            g_monitors[g_monitorCount].monitorDevicePath[sizeof(g_monitors[g_monitorCount].monitorDevicePath) - 1] = '\0';
        }

        // Format display name with friendly name, resolution, and primary indicator
        snprintf(g_monitors[g_monitorCount].displayName,
                sizeof(g_monitors[g_monitorCount].displayName),
                "%s (%dx%d)%s",
                g_monitors[g_monitorCount].friendlyName,
                g_monitors[g_monitorCount].width,
                g_monitors[g_monitorCount].height,
                g_monitors[g_monitorCount].isPrimary ? " [Primary]" : "");

        g_monitorCount++;
    }

    return TRUE;
}

LRESULT CALLBACK MonitorWindowProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam) {
    static DWORD ignoreInputUntil = 0;

    switch (message) {
        case WM_CREATE:
            ignoreInputUntil = GetTickCount() + INPUT_IGNORE_DELAY_MS;
            break;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            RECT rect;
            GetClientRect(hWnd, &rect);
            FillRect(hdc, &rect, g_blackBrush);
            EndPaint(hWnd, &ps);
            break;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (GetTickCount() < ignoreInputUntil) {
                break;
            }
            LogMessage("Input detected on monitor window (msg: %u)", message);
            if (g_app.config.perMonitorInputDetection) {
                for (int i = 0; i < g_monitorCount; i++) {
                    if (g_monitorStates[i].hScreenSaverWnd == hWnd) {
                        HideScreenSaverOnMonitor(i);
                        break;
                    }
                }
                if (!IsAnyMonitorActive()) {
                    g_app.screenSaverActive = 0;
                }
                UpdateTrayIcon(IsAnyMonitorActive() ? 1 : 0);
            } else {
                HideScreenSaver();
                UpdateTrayIcon(0);
            }
            break;
        default:
            return DefWindowProc(hWnd, message, wParam, lParam);
    }
    return 0;
}

int ConfigFileExists() {
    char appDataPath[MAX_PATH];
    char configPath[MAX_PATH];
    GetAppDataPath(appDataPath, sizeof(appDataPath));
    sprintf_s(configPath, sizeof(configPath), "%s\\oled_aegis.ini", appDataPath);

    FILE* f = fopen(configPath, "r");
    if (f) {
        fclose(f);
        return 1;
    }
    return 0;
}

void LoadConfig() {
    char appDataPath[MAX_PATH];
    char configPath[MAX_PATH];
    GetAppDataPath(appDataPath, sizeof(appDataPath));
    sprintf_s(configPath, sizeof(configPath), "%s\\oled_aegis.ini", appDataPath);

    g_app.config.monitorCount = g_monitorCount;
    for (int i = 0; i < MAX_MONITOR_COUNT; i++) {
        g_app.config.monitorsEnabled[i] = (i < g_monitorCount) ? 1 : 0;
    }

    int hadMonitorConfig = 0;  // Track if we found any monitor config entries
    int anyMonitorMatched = 0; // Track if any monitor config matched current monitors

    FILE* f = fopen(configPath, "r");
    if (f) {
        char line[512];  // Increased buffer size for longer device paths
        while (fgets(line, sizeof(line), f)) {
            // Strip inline comments (everything after ';')
            char* comment = strchr(line, ';');
            if (comment) *comment = '\0';

            // Trim trailing whitespace
            size_t len = strlen(line);
            while (len > 0 && (line[len-1] == ' ' || line[len-1] == '\t' || line[len-1] == '\n' || line[len-1] == '\r')) {
                line[--len] = '\0';
            }

            char key[300], value[64];  // Increased key size for device paths
            if (sscanf(line, "%299[^=]=%63s", key, value) == 2) {
                if (strcmp(key, "idleTimeout") == 0) {
                    g_app.config.idleTimeout = atoi(value);
                } else if (strcmp(key, "checkInterval") == 0) {
                    g_app.config.checkInterval = atoi(value);
                } else if (strcmp(key, "audioDetectionEnabled") == 0) {
                    g_app.config.mediaDetectionEnabled = atoi(value);
                } else if (strcmp(key, "mediaDetectionEnabled") == 0) {
                    g_app.config.mediaDetectionEnabled = atoi(value);
                } else if (strcmp(key, "allowScreenSaverDuringTwitchMedia") == 0) {
                    g_app.config.allowScreenSaverDuringTwitchMedia = atoi(value);
                } else if (strcmp(key, "startupEnabled") == 0) {
                    g_app.config.startupEnabled = atoi(value);
                } else if (strcmp(key, "debugMode") == 0) {
                    g_app.config.debugMode = atoi(value);
                } else if (strcmp(key, "perMonitorInputDetection") == 0) {
                    g_app.config.perMonitorInputDetection = atoi(value);
                } else if (strcmp(key, "pixelShiftCompensation") == 0) {
                    g_app.config.pixelShiftCompensation = atoi(value);
                } else if (strcmp(key, "uiTheme") == 0) {
                    g_app.config.uiTheme = atoi(value);
                } else if (strncmp(key, "monitorEnabled_", 15) == 0) {
                    const char* identifier = key + 15;
                    hadMonitorConfig = 1;

                    // Try matching by device path first (new format)
                    int idx = FindMonitorByDevicePath(identifier);
                    if (idx < 0) {
                        // Fall back to device name match (legacy format: \\.\DISPLAY1)
                        idx = FindMonitorByDeviceName(identifier);
                    }

                    if (idx >= 0 && idx < MAX_MONITOR_COUNT) {
                        g_app.config.monitorsEnabled[idx] = atoi(value);
                        if (atoi(value)) {
                            anyMonitorMatched = 1;
                        }
                        LogMessage("Config: matched monitor %d (%s) from identifier: %s",
                                  idx, g_monitors[idx].friendlyName, identifier);
                    } else {
                        LogMessage("Config: no match for monitor identifier: %s", identifier);
                    }
                } else if (strncmp(key, "monitor", 7) == 0 && key[7] >= '0' && key[7] <= '9') {
                    // Legacy format: monitor0=1, monitor1=0, etc.
                    int idx = atoi(key + 7);
                    hadMonitorConfig = 1;
                    if (idx >= 0 && idx < MAX_MONITOR_COUNT && idx < g_monitorCount) {
                        g_app.config.monitorsEnabled[idx] = atoi(value);
                        if (atoi(value)) {
                            anyMonitorMatched = 1;
                        }
                    }
                }
            }
        }
        fclose(f);
    }

    // Fallback: if we had monitor config but none matched, enable the primary monitor
    // This handles the case where display configuration changed (monitors unplugged/replugged)
    if (hadMonitorConfig && !anyMonitorMatched) {
        for (int i = 0; i < g_monitorCount; i++) {
            g_app.config.monitorsEnabled[i] = 0;
        }

        int primaryIdx = FindPrimaryMonitorIndex();
        if (primaryIdx >= 0) {
            g_app.config.monitorsEnabled[primaryIdx] = 1;
            LogMessage("Config fallback: no monitors matched saved config, enabled primary monitor %d (%s)",
                      primaryIdx, g_monitors[primaryIdx].friendlyName);
        }
    }

    ClampConfigValues();
}

void SaveConfig() {
    char appDataPath[MAX_PATH];
    char configPath[MAX_PATH];
    GetAppDataPath(appDataPath, sizeof(appDataPath));
    sprintf_s(configPath, sizeof(configPath), "%s\\oled_aegis.ini", appDataPath);

    FILE* f = fopen(configPath, "w");
    if (f) {
        fprintf(f, "idleTimeout=%d\n", g_app.config.idleTimeout);
        fprintf(f, "checkInterval=%d\n", g_app.config.checkInterval);
        fprintf(f, "mediaDetectionEnabled=%d\n", g_app.config.mediaDetectionEnabled);
        fprintf(f, "allowScreenSaverDuringTwitchMedia=%d\n", g_app.config.allowScreenSaverDuringTwitchMedia);
        fprintf(f, "startupEnabled=%d\n", g_app.config.startupEnabled);
        fprintf(f, "debugMode=%d\n", g_app.config.debugMode);
        fprintf(f, "perMonitorInputDetection=%d\n", g_app.config.perMonitorInputDetection);
        fprintf(f, "pixelShiftCompensation=%d\n", g_app.config.pixelShiftCompensation);
        fprintf(f, "uiTheme=%d\n", g_app.config.uiTheme);
        // Save monitor settings using persistent device path as key, with comment showing friendly name
        for (int i = 0; i < g_monitorCount; i++) {
            fprintf(f, "monitorEnabled_%s=%d ; %s\n",
                    g_monitors[i].monitorDevicePath,
                    g_app.config.monitorsEnabled[i],
                    g_monitors[i].displayName);
        }
        fclose(f);
    }
}

void UpdateStartupRegistry() {
    HKEY hKey;
    WCHAR exePath[MAX_PATH];
    GetModuleFileNameW(NULL, exePath, MAX_PATH);

    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        if (g_app.config.startupEnabled) {
            DWORD valueSize = (DWORD)((wcslen(exePath) + 1) * sizeof(WCHAR));
            LONG result = RegSetValueExW(hKey, APP_NAME, 0, REG_SZ, (BYTE*)exePath, valueSize);
            if (result == ERROR_SUCCESS) {
                RegFlushKey(hKey);
            }
        } else {
            RegDeleteValueW(hKey, APP_NAME);
        }
        RegCloseKey(hKey);
    }
}

DWORD GetIdleTime() {
    LASTINPUTINFO lii;
    lii.cbSize = sizeof(LASTINPUTINFO);
    GetLastInputInfo(&lii);
    return GetTickCount() - lii.dwTime;
}

int GetMonitorIndexFromPoint(POINT pt) {
    for (int i = 0; i < g_monitorCount; i++) {
        if (PtInRect(&g_monitors[i].rect, pt)) {
            return i;
        }
    }
    return -1;
}

int GetMonitorIndexFromRect(RECT rect) {
    POINT center = {
        (rect.left + rect.right) / 2,
        (rect.top + rect.bottom) / 2
    };
    return GetMonitorIndexFromPoint(center);
}

int IsAnyMonitorActive() {
    for (int i = 0; i < g_monitorCount; i++) {
        if (g_monitorStates[i].screenSaverActive) {
            return 1;
        }
    }
    return 0;
}

int IsAnyMonitorEnabled() {
    for (int i = 0; i < g_monitorCount; i++) {
        if (g_monitorStates[i].enabled) {
            return 1;
        }
    }
    return 0;
}

int FindMonitorByDeviceName(const char* deviceName) {
    for (int i = 0; i < g_monitorCount; i++) {
        if (strcmp(g_monitors[i].deviceName, deviceName) == 0) {
            return i;
        }
    }
    return -1;
}

int FindMonitorByDevicePath(const char* devicePath) {
    for (int i = 0; i < g_monitorCount; i++) {
        if (strcmp(g_monitors[i].monitorDevicePath, devicePath) == 0) {
            return i;
        }
    }
    return -1;
}

int FindPrimaryMonitorIndex() {
    for (int i = 0; i < g_monitorCount; i++) {
        if (g_monitors[i].isPrimary) {
            return i;
        }
    }
    return -1;
}

void HideScreenSaverOnMonitor(int monitorIndex) {
    if (monitorIndex < 0 || monitorIndex >= g_monitorCount) return;

    if (g_monitorStates[monitorIndex].hScreenSaverWnd) {
        ShowWindow(g_monitorStates[monitorIndex].hScreenSaverWnd, SW_HIDE);
        LogMessage("Screen saver window hidden on monitor %d", monitorIndex);
    }

    g_monitorStates[monitorIndex].screenSaverActive = 0;
    g_monitorStates[monitorIndex].lastInputTime = time(NULL);
}

void EnumerateMonitors() {
    g_monitorCount = 0;
    EnumDisplayMonitors(NULL, NULL, EnumMonitorCallback, 0);
    LogMessage("Enumerated %d monitors", g_monitorCount);
}

int IsAudiblePlaybackActive() {
    static int lastAudioState = -1;
    int isActive = 0;
    float highestPeak = 0.0f;
    int shouldUninitialize = 0;

    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) {
        shouldUninitialize = 1;
    } else if (hr != RPC_E_CHANGED_MODE) {
        if (lastAudioState != 0) {
            LogMessage("Audio detection: CoInitializeEx failed with hr=0x%08X", (unsigned int)hr);
            lastAudioState = 0;
        }
        return 0;
    }

    IMMDeviceEnumerator* deviceEnumerator = NULL;
    IMMDevice* defaultDevice = NULL;
    IAudioSessionManager2* sessionManager = NULL;
    IAudioSessionEnumerator* sessionEnumerator = NULL;

    hr = CoCreateInstance(
        &CLSID_MMDeviceEnumerator,
        NULL,
        CLSCTX_ALL,
        &IID_IMMDeviceEnumerator,
        (void**)&deviceEnumerator
    );

    if (SUCCEEDED(hr)) {
        hr = deviceEnumerator->lpVtbl->GetDefaultAudioEndpoint(
            deviceEnumerator,
            eRender,
            eMultimedia,
            &defaultDevice
        );
    }

    if (SUCCEEDED(hr)) {
        hr = defaultDevice->lpVtbl->Activate(
            defaultDevice,
            &IID_IAudioSessionManager2,
            CLSCTX_ALL,
            NULL,
            (void**)&sessionManager
        );
    }

    if (SUCCEEDED(hr)) {
        hr = sessionManager->lpVtbl->GetSessionEnumerator(sessionManager, &sessionEnumerator);
    }

    if (SUCCEEDED(hr)) {
        int sessionCount = 0;
        if (SUCCEEDED(sessionEnumerator->lpVtbl->GetCount(sessionEnumerator, &sessionCount))) {
            for (int i = 0; i < sessionCount; i++) {
                IAudioSessionControl* sessionControl = NULL;
                if (SUCCEEDED(sessionEnumerator->lpVtbl->GetSession(sessionEnumerator, i, &sessionControl))) {
                    AudioSessionState sessionState = AudioSessionStateInactive;
                    if (SUCCEEDED(sessionControl->lpVtbl->GetState(sessionControl, &sessionState)) &&
                        sessionState == AudioSessionStateActive) {
                        IAudioMeterInformation* meterInformation = NULL;
                        if (SUCCEEDED(sessionControl->lpVtbl->QueryInterface(
                                sessionControl,
                                &IID_IAudioMeterInformation,
                                (void**)&meterInformation))) {
                            float peak = 0.0f;
                            if (SUCCEEDED(meterInformation->lpVtbl->GetPeakValue(meterInformation, &peak))) {
                                if (peak > highestPeak) {
                                    highestPeak = peak;
                                }

                                if (peak > AUDIO_ACTIVE_PEAK_THRESHOLD) {
                                    isActive = 1;
                                }
                            }
                            meterInformation->lpVtbl->Release(meterInformation);
                        }
                    }
                    sessionControl->lpVtbl->Release(sessionControl);
                }

                if (isActive) {
                    break;
                }
            }
        }
    }

    if (sessionEnumerator) sessionEnumerator->lpVtbl->Release(sessionEnumerator);
    if (sessionManager) sessionManager->lpVtbl->Release(sessionManager);
    if (defaultDevice) defaultDevice->lpVtbl->Release(defaultDevice);
    if (deviceEnumerator) deviceEnumerator->lpVtbl->Release(deviceEnumerator);

    if (shouldUninitialize) {
        CoUninitialize();
    }

    if (isActive != lastAudioState) {
        LogMessage("Audio detection: state changed to %s (peak=%.6f)",
                   isActive ? "ACTIVE" : "INACTIVE", highestPeak);
        lastAudioState = isActive;
    }

    return isActive;
}

int IsMediaPlaying() {
    static int lastMediaState = -1;

    if (!g_app.config.mediaDetectionEnabled) {
        return 0;
    }

    ULONG executionState = 0;
    NTSTATUS status = CallNtPowerInformation(
        SystemExecutionState,
        NULL, 0,
        &executionState, sizeof(executionState)
    );

    if (status == 0) {
        int displayRequired = (executionState & ES_DISPLAY_REQUIRED) != 0;
        int audioActive = IsAudiblePlaybackActive();
        // Browser pages can keep ES_DISPLAY_REQUIRED and audio sessions active even when paused.
        int isPlaying = displayRequired && audioActive;
        // Only log when state changes to reduce noise
        if (isPlaying != lastMediaState) {
            LogMessage("Media detection: state changed to %s (displayRequired=%d, audioActive=%d, executionState=0x%08X)",
                     isPlaying ? "PLAYING" : "NOT_PLAYING", displayRequired, audioActive, executionState);
            lastMediaState = isPlaying;
        }
        return isPlaying;
    }

    LogMessage("Media detection: CallNtPowerInformation failed with status=%d", status);
    return 0;
}

// Get the process name (e.g., "explorer.exe") from a window handle
// Returns 1 on success, 0 on failure
int GetProcessNameFromHwnd(HWND hWnd, char* buffer, int bufferSize) {
    if (!hWnd || !buffer || bufferSize <= 0) return 0;

    DWORD pid = 0;
    GetWindowThreadProcessId(hWnd, &pid);
    if (pid == 0) return 0;

    HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hProcess) {
        // Try with fewer permissions
        hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hProcess) return 0;
    }

    DWORD result = GetModuleBaseNameA(hProcess, NULL, buffer, bufferSize);
    CloseHandle(hProcess);

    return result > 0 ? 1 : 0;
}

int ContainsIgnoreCase(const char* haystack, const char* needle) {
    if (!haystack || !needle) return 0;

    size_t needleLen = strlen(needle);
    if (needleLen == 0) return 1;

    for (const char* p = haystack; *p; p++) {
        if (_strnicmp(p, needle, needleLen) == 0) {
            return 1;
        }
    }

    return 0;
}

int ProcessNameMatchesAny(const char* processName, const char* const* names, int count) {
    if (!processName) return 0;

    for (int i = 0; i < count; i++) {
        if (_stricmp(processName, names[i]) == 0) {
            return 1;
        }
    }

    return 0;
}

int IsKnownBrowserProcess(const char* processName) {
    static const char* const browserProcesses[] = {
        "chrome.exe",
        "msedge.exe",
        "firefox.exe",
        "brave.exe",
        "opera.exe",
        "opera_gx.exe",
        "vivaldi.exe",
        "arc.exe",
        "thorium.exe",
        "zen.exe"
    };

    return ProcessNameMatchesAny(
        processName,
        browserProcesses,
        (int)(sizeof(browserProcesses) / sizeof(browserProcesses[0]))
    );
}

int IsKnownMediaProcess(const char* processName) {
    static const char* const mediaProcesses[] = {
        "vlc.exe",
        "mpv.exe",
        "mpvnet.exe",
        "potplayer.exe",
        "potplayermini.exe",
        "potplayermini64.exe",
        "wmplayer.exe",
        "mpc-hc.exe",
        "mpc-hc64.exe",
        "mpc-be.exe",
        "mpc-be64.exe",
        "kodi.exe",
        "plex.exe",
        "plexamp.exe",
        "jellyfinmediaplayer.exe",
        "embytheater.exe",
        "video.ui.exe",
        "spotify.exe",
        "music.ui.exe",
        "itunes.exe",
        "applemusic.exe"
    };

    return ProcessNameMatchesAny(
        processName,
        mediaProcesses,
        (int)(sizeof(mediaProcesses) / sizeof(mediaProcesses[0]))
    );
}

int WindowTitleHasMediaHint(const char* title) {
    static const char* const mediaTitleHints[] = {
        "YouTube",
        "YouTube Music",
        "Twitch",
        "Netflix",
        "Hulu",
        "Disney+",
        "Prime Video",
        "Amazon Prime",
        "HBO Max",
        "Paramount+",
        "Peacock",
        "Crunchyroll",
        "Vimeo",
        "Dailymotion",
        "Plex",
        "Jellyfin",
        "Emby",
        "Spotify",
        "SoundCloud",
        "Bandcamp",
        "Apple Music",
        "Media Player",
        "VLC media player",
        "Picture in picture"
    };

    if (!title || title[0] == '\0') return 0;

    for (int i = 0; i < (int)(sizeof(mediaTitleHints) / sizeof(mediaTitleHints[0])); i++) {
        if (ContainsIgnoreCase(title, mediaTitleHints[i])) {
            return 1;
        }
    }

    return 0;
}

int IsTwitchMediaWindow(const char* processName, const char* title) {
    if (!IsKnownBrowserProcess(processName)) {
        return 0;
    }

    return ContainsIgnoreCase(title, "Twitch") || ContainsIgnoreCase(title, "twitch.tv");
}

int GetMediaWindowCandidateStrength(const char* processName, const char* title) {
    if (IsKnownMediaProcess(processName)) {
        return 2;
    }

    if (IsKnownBrowserProcess(processName)) {
        return WindowTitleHasMediaHint(title) ? 2 : 1;
    }

    if (WindowTitleHasMediaHint(title)) {
        return 2;
    }

    return 0;
}

int IsWindowCloakedCompat(HWND hWnd) {
    DWORD cloaked = 0;
    HRESULT hr = DwmGetWindowAttribute(hWnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    return SUCCEEDED(hr) && cloaked != 0;
}

LONGLONG RectArea(const RECT* rect) {
    LONG width = rect->right - rect->left;
    LONG height = rect->bottom - rect->top;

    if (width <= 0 || height <= 0) {
        return 0;
    }

    return (LONGLONG)width * (LONGLONG)height;
}

LONGLONG RectIntersectionArea(const RECT* a, const RECT* b) {
    LONG left = a->left > b->left ? a->left : b->left;
    LONG top = a->top > b->top ? a->top : b->top;
    LONG right = a->right < b->right ? a->right : b->right;
    LONG bottom = a->bottom < b->bottom ? a->bottom : b->bottom;

    if (right <= left || bottom <= top) {
        return 0;
    }

    return (LONGLONG)(right - left) * (LONGLONG)(bottom - top);
}

int GetVisibleWindowRect(HWND hWnd, RECT* rect) {
    RECT frameRect;
    HRESULT hr = DwmGetWindowAttribute(hWnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frameRect, sizeof(frameRect));
    if (SUCCEEDED(hr) && RectArea(&frameRect) > 0) {
        *rect = frameRect;
        return 1;
    }

    return GetWindowRect(hWnd, rect) != 0;
}

void MarkMediaWindowMonitors(MediaWindowEnumContext* ctx, const RECT* windowRect, int strength) {
    int marked = 0;
    LONGLONG windowArea = RectArea(windowRect);

    if (windowArea < MIN_MEDIA_WINDOW_AREA) {
        return;
    }

    for (int i = 0; i < g_monitorCount; i++) {
        LONGLONG intersectionArea = RectIntersectionArea(windowRect, &g_monitors[i].rect);
        double overlapRatio = (double)intersectionArea / (double)windowArea;
        if (intersectionArea >= MIN_MEDIA_WINDOW_AREA && overlapRatio >= MIN_MEDIA_WINDOW_OVERLAP_RATIO) {
            if (strength >= 2) {
                ctx->strongMediaOnMonitor[i] = 1;
            } else {
                ctx->weakMediaOnMonitor[i] = 1;
            }
            marked = 1;
        }
    }

    if (!marked) {
        int monitorIndex = GetMonitorIndexFromRect(*windowRect);
        if (monitorIndex >= 0 && monitorIndex < g_monitorCount) {
            if (strength >= 2) {
                ctx->strongMediaOnMonitor[monitorIndex] = 1;
            } else {
                ctx->weakMediaOnMonitor[monitorIndex] = 1;
            }
        }
    }
}

BOOL CALLBACK EnumMediaWindowCallback(HWND hWnd, LPARAM lParam) {
    MediaWindowEnumContext* ctx = (MediaWindowEnumContext*)lParam;

    if (!IsWindowVisible(hWnd) || IsIconic(hWnd) || IsWindowCloakedCompat(hWnd)) {
        return TRUE;
    }

    LONG_PTR exStyle = GetWindowLongPtr(hWnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) != 0) {
        return TRUE;
    }

    RECT rect;
    if (!GetVisibleWindowRect(hWnd, &rect)) {
        return TRUE;
    }

    if (RectArea(&rect) <= 0) {
        return TRUE;
    }

    char processName[MAX_PATH] = {0};
    if (!GetProcessNameFromHwnd(hWnd, processName, sizeof(processName))) {
        return TRUE;
    }

    char title[512] = {0};
    GetWindowTextA(hWnd, title, sizeof(title));

    if (g_app.config.allowScreenSaverDuringTwitchMedia && IsTwitchMediaWindow(processName, title)) {
        ctx->ignoredTwitchWindowCount++;
        return TRUE;
    }

    int strength = GetMediaWindowCandidateStrength(processName, title);
    if (strength == 0) {
        return TRUE;
    }

    if (strength >= 2) {
        ctx->strongWindowCount++;
    } else {
        ctx->weakWindowCount++;
    }

    MarkMediaWindowMonitors(ctx, &rect, strength);
    return TRUE;
}

int UpdateMediaMonitorStates(int mediaOnMonitor[MAX_MONITOR_COUNT]) {
    static DWORD lastLoggedMask = (DWORD)-1;
    static DWORD lastScanTick = 0;
    static int hasCachedState = 0;
    static int cachedAnyMedia = 0;
    static int cachedMediaOnMonitor[MAX_MONITOR_COUNT] = {0};
    static int cachedMediaDetectionEnabled = -1;
    static int cachedTwitchMediaBypass = -1;

    for (int i = 0; i < MAX_MONITOR_COUNT; i++) {
        mediaOnMonitor[i] = 0;
    }

    if (cachedMediaDetectionEnabled != g_app.config.mediaDetectionEnabled ||
        cachedTwitchMediaBypass != g_app.config.allowScreenSaverDuringTwitchMedia) {
        hasCachedState = 0;
        lastLoggedMask = (DWORD)-1;
        cachedMediaDetectionEnabled = g_app.config.mediaDetectionEnabled;
        cachedTwitchMediaBypass = g_app.config.allowScreenSaverDuringTwitchMedia;
    }

    if (!g_app.config.mediaDetectionEnabled) {
        hasCachedState = 0;
        if (lastLoggedMask != 0) {
            LogMessage("Media monitor detection: disabled");
            lastLoggedMask = 0;
        }
        return 0;
    }

    DWORD nowTick = GetTickCount();
    if (hasCachedState && (DWORD)(nowTick - lastScanTick) < MEDIA_DETECTION_CACHE_MS) {
        for (int i = 0; i < MAX_MONITOR_COUNT; i++) {
            mediaOnMonitor[i] = cachedMediaOnMonitor[i];
        }
        return cachedAnyMedia;
    }

    lastScanTick = nowTick;

    int globalMediaPlaying = IsMediaPlaying();

    if (!globalMediaPlaying) {
        for (int i = 0; i < MAX_MONITOR_COUNT; i++) {
            cachedMediaOnMonitor[i] = 0;
        }
        hasCachedState = 1;
        cachedAnyMedia = 0;

        if (lastLoggedMask != 0) {
            LogMessage("Media monitor detection: no active media monitors");
            lastLoggedMask = 0;
        }
        return 0;
    }

    MediaWindowEnumContext ctx = {0};
    EnumWindows(EnumMediaWindowCallback, (LPARAM)&ctx);

    int usedGlobalFallback = 0;
    int usedTwitchBypass = 0;
    int mappedMonitorCount = 0;
    if (ctx.strongWindowCount > 0) {
        for (int i = 0; i < g_monitorCount; i++) {
            mediaOnMonitor[i] = ctx.strongMediaOnMonitor[i];
            if (mediaOnMonitor[i]) mappedMonitorCount++;
        }
    }

    if (mappedMonitorCount == 0 && ctx.strongWindowCount == 0 && ctx.ignoredTwitchWindowCount > 0) {
        // When Twitch playback is explicitly allowed to be covered, treat the global
        // Windows media signal as explained by the ignored Twitch browser window.
        usedTwitchBypass = 1;
    } else if (mappedMonitorCount == 0 && ctx.weakWindowCount > 0) {
        for (int i = 0; i < g_monitorCount; i++) {
            mediaOnMonitor[i] = ctx.weakMediaOnMonitor[i];
            if (mediaOnMonitor[i]) mappedMonitorCount++;
        }
    }

    if (mappedMonitorCount == 0 && !usedTwitchBypass) {
        // If Windows reports media playback but we cannot map it to a visible window, keep
        // the previous conservative behavior so playback is not accidentally covered.
        for (int i = 0; i < g_monitorCount; i++) {
            mediaOnMonitor[i] = g_monitorStates[i].enabled ? 1 : 0;
        }
        usedGlobalFallback = 1;
    }

    DWORD mask = 0;
    for (int i = 0; i < g_monitorCount && i < 32; i++) {
        if (mediaOnMonitor[i]) {
            mask |= (1u << i);
        }
    }

    hasCachedState = 1;
    cachedAnyMedia = mask != 0;
    for (int i = 0; i < MAX_MONITOR_COUNT; i++) {
        cachedMediaOnMonitor[i] = mediaOnMonitor[i];
    }

    if (mask != lastLoggedMask) {
        LogMessage("Media monitor detection: mask=0x%08X (strongWindows=%d, weakWindows=%d, ignoredTwitchWindows=%d, twitchBypass=%d, fallback=%d)",
                   mask, ctx.strongWindowCount, ctx.weakWindowCount, ctx.ignoredTwitchWindowCount,
                   usedTwitchBypass, usedGlobalFallback);
        lastLoggedMask = mask;
    }

    return cachedAnyMedia;
}

// Check if a Windows shell overlay window (Start Menu, Task View, Action Center) is open
// Returns the number of shell windows detected (0, 1, or 2 if both Start Menu and Action Center)
int IsShellWindowOpen() {
    HWND hFg = GetForegroundWindow();
    if (!hFg) {
        LogMessage("Shell detection: No foreground window");
        return 0;
    }

    char processName[MAX_PATH] = {0};
    if (!GetProcessNameFromHwnd(hFg, processName, sizeof(processName))) {
        LogMessage("Shell detection: Could not get process name for foreground window");
        return 0;
    }

    char className[256] = {0};
    GetClassNameA(hFg, className, sizeof(className));

    LogMessage("Shell detection: Foreground window - process='%s', class='%s'", processName, className);

    int shellWindowCount = 0;

    // Check for known shell host processes
    // ShellExperienceHost.exe - Start Menu, Action Center on Windows 11
    // SearchHost.exe - Windows Search/Start Menu
    // StartMenuExperienceHost.exe - Start Menu on Windows 10
    // ShellHost.exe - Action Center / Control Center on Windows 11
    if (_stricmp(processName, "ShellExperienceHost.exe") == 0 ||
        _stricmp(processName, "SearchHost.exe") == 0 ||
        _stricmp(processName, "StartMenuExperienceHost.exe") == 0 ||
        _stricmp(processName, "ShellHost.exe") == 0) {

        LogMessage("Shell detection: Shell host process detected: %s", processName);
        shellWindowCount = 1;
    }

    // Additional check: Task View is hosted by explorer.exe with specific window classes
    if (_stricmp(processName, "explorer.exe") == 0) {
        // Task View uses Windows.UI.Core.CoreWindow or XamlExplorerHostIslandWindow
        if (strstr(className, "Windows.UI.Core.CoreWindow") != NULL ||
            strstr(className, "XamlExplorerHostIslandWindow") != NULL) {

            LogMessage("Shell detection: Explorer shell window detected: class=%s", className);
            shellWindowCount = 1;
        }
    }

    if (shellWindowCount == 0) {
        LogMessage("Shell detection: No shell windows detected");
    }

    return shellWindowCount;
}

// Send Escape key(s) to close shell windows (Start Menu, Task View, Action Center)
void CloseShellWindows(int escapeCount) {
    LogMessage("Sending %d Escape key(s) to close shell windows", escapeCount);

    for (int i = 0; i < escapeCount; i++) {
        INPUT input[2] = {0};

        // Key down
        input[0].type = INPUT_KEYBOARD;
        input[0].ki.wVk = VK_ESCAPE;
        input[0].ki.dwFlags = 0;

        // Key up
        input[1].type = INPUT_KEYBOARD;
        input[1].ki.wVk = VK_ESCAPE;
        input[1].ki.dwFlags = KEYEVENTF_KEYUP;

        UINT sent = SendInput(2, input, sizeof(INPUT));
        LogMessage("SendInput returned %u (expected 2)", sent);

        // Small delay between escape presses if sending multiple
        if (i < escapeCount - 1) {
            Sleep(50);
        }
    }
}

void ShowScreenSaverOnMonitor(int monitorIndex, int isManual) {
    if (monitorIndex < 0 || monitorIndex >= g_monitorCount) return;
    if (!g_monitorStates[monitorIndex].enabled) return;
    if (g_monitorStates[monitorIndex].screenSaverActive) return;

    if (g_app.config.perMonitorInputDetection) {
        int wasInactiveCount = 0;
        for (int i = 0; i < g_monitorCount; i++) {
            if (g_monitorStates[i].enabled && !g_monitorStates[i].screenSaverActive) {
                wasInactiveCount++;
            }
        }

        if (wasInactiveCount == 1) {
            int sentEscapeKeys = 0;
            for (int attempt = 0; attempt < SHELL_CLOSE_MAX_ATTEMPTS; attempt++) {
                int shellWindowCount = IsShellWindowOpen();
                if (shellWindowCount > 0) {
                    LogMessage("Shell window(s) detected before last monitor activation (attempt %d), closing them", attempt + 1);
                    CloseShellWindows(1);
                    Sleep(SHELL_CLOSE_DELAY_MS);
                    sentEscapeKeys = 1;
                } else {
                    break;
                }
            }

            if (sentEscapeKeys) {
                for (int i = 0; i < g_monitorCount; i++) {
                    g_monitorStates[i].lastInputTime = time(NULL);
                }
            }
        }
    } else {
        int sentEscapeKeys = 0;
        for (int attempt = 0; attempt < SHELL_CLOSE_MAX_ATTEMPTS; attempt++) {
            int shellWindowCount = IsShellWindowOpen();
            if (shellWindowCount > 0) {
                LogMessage("Shell window(s) detected before screen saver activation (attempt %d), closing them", attempt + 1);
                CloseShellWindows(1);
                Sleep(SHELL_CLOSE_DELAY_MS);
                sentEscapeKeys = 1;
            } else {
                break;
            }
        }

        if (sentEscapeKeys) {
            g_app.isManualActivation = 1;
            g_app.manualActivationTime = GetTickCount();
        }
    }

    if (g_monitorStates[monitorIndex].hScreenSaverWnd) {
        // Reposition and resize in case the pixel shift compensation setting changed since the
        // window was last created.
        int pad = g_app.config.pixelShiftCompensation;
        LONG_PTR exStyle = GetWindowLongPtrW(g_monitorStates[monitorIndex].hScreenSaverWnd, GWL_EXSTYLE);
        if ((exStyle & WS_EX_NOACTIVATE) == 0) {
            SetWindowLongPtrW(g_monitorStates[monitorIndex].hScreenSaverWnd, GWL_EXSTYLE, exStyle | WS_EX_NOACTIVATE);
        }
        SetWindowPos(g_monitorStates[monitorIndex].hScreenSaverWnd, HWND_TOPMOST,
                     g_monitors[monitorIndex].rect.left   - pad,
                     g_monitors[monitorIndex].rect.top    - pad,
                     g_monitors[monitorIndex].rect.right  - g_monitors[monitorIndex].rect.left + pad * 2,
                     g_monitors[monitorIndex].rect.bottom - g_monitors[monitorIndex].rect.top  + pad * 2,
                     SWP_NOACTIVATE);
        ShowWindow(g_monitorStates[monitorIndex].hScreenSaverWnd, SW_SHOWNOACTIVATE);
        UpdateWindow(g_monitorStates[monitorIndex].hScreenSaverWnd);
        g_monitorStates[monitorIndex].screenSaverActive = 1;
        LogMessage("Screen saver window shown on monitor %d (reused)", monitorIndex);
    } else {
        // Expand the window beyond the monitor's reported bounds by the pixel shift compensation
        // amount on all four sides. This ensures hardware pixel shift (used by some OLED panels
        // to reduce burn-in) cannot expose the desktop behind the screen saver window.
        int pad = g_app.config.pixelShiftCompensation;
        HWND hWnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                   L"OLEDAegisScreen", L"",
                                   WS_POPUP,
                                   g_monitors[monitorIndex].rect.left   - pad,
                                   g_monitors[monitorIndex].rect.top    - pad,
                                   g_monitors[monitorIndex].rect.right  - g_monitors[monitorIndex].rect.left + pad * 2,
                                   g_monitors[monitorIndex].rect.bottom - g_monitors[monitorIndex].rect.top  + pad * 2,
                                   NULL, NULL, GetModuleHandle(NULL), NULL);

        if (hWnd) {
            ShowWindow(hWnd, SW_SHOWNOACTIVATE);
            UpdateWindow(hWnd);
            g_monitorStates[monitorIndex].hScreenSaverWnd = hWnd;
            g_monitorStates[monitorIndex].screenSaverActive = 1;
            LogMessage("Screen saver window created on monitor %d", monitorIndex);
        }
    }

    if (!g_app.config.perMonitorInputDetection) {
        HideCursorForScreenSaver("screen saver activation");
    }
}

void ShowScreenSaver(int isManual) {
    if (g_app.screenSaverActive && !g_app.config.perMonitorInputDetection) return;

    if (g_app.config.perMonitorInputDetection && !isManual) {
        return;
    }

    if (isManual) {
        g_app.isManualActivation = 1;
        g_app.manualActivationTime = GetTickCount();
        LogMessage("Showing screen saver (manual activation)");
    }

    if (!g_app.config.perMonitorInputDetection) {
        int sentEscapeKeys = 0;
        for (int attempt = 0; attempt < SHELL_CLOSE_MAX_ATTEMPTS; attempt++) {
            int shellWindowCount = IsShellWindowOpen();
            if (shellWindowCount > 0) {
                LogMessage("Shell window(s) detected before screen saver activation (attempt %d), closing them", attempt + 1);
                CloseShellWindows(1);
                Sleep(SHELL_CLOSE_DELAY_MS);
                sentEscapeKeys = 1;
            } else {
                break;
            }
        }

        if (sentEscapeKeys && !isManual) {
            g_app.isManualActivation = 1;
            g_app.manualActivationTime = GetTickCount();
            LogMessage("Showing screen saver (automatic activation, with input cooldown due to shell window closure)");
        } else if (!isManual) {
            g_app.isManualActivation = 0;
            g_app.manualActivationTime = 0;
            LogMessage("Showing screen saver (automatic activation)");
        }
    }

    LogMessage("%d monitors detected", g_monitorCount);

    int windowsCreated = 0;
    time_t now = time(NULL);

    for (int i = 0; i < g_monitorCount; i++) {
        if (g_monitorStates[i].enabled && !g_monitorStates[i].screenSaverActive) {
            if (g_app.config.perMonitorInputDetection) {
                g_monitorStates[i].lastInputTime = now;
            }
            ShowScreenSaverOnMonitor(i, isManual);
            windowsCreated++;
        }
    }

    LogMessage("Activated screen saver on %d monitors", windowsCreated);

    g_app.screenSaverActive = IsAnyMonitorActive() ? 1 : 0;
    if (g_app.screenSaverActive) {
        FinishScreenSaverActivation(isManual ? "manual screen saver activation" : "screen saver activation");
    }
}

void HideScreenSaver() {
    if (!g_app.screenSaverActive && !IsAnyMonitorActive()) return;

    LogMessage("Hiding screen saver");

    for (int i = 0; i < g_monitorCount; i++) {
        if (g_monitorStates[i].screenSaverActive) {
            HideScreenSaverOnMonitor(i);
        }
    }

    g_app.screenSaverActive = 0;
    g_app.manualActivationTime = 0;
    g_app.isManualActivation = 0;
    if (g_app.hWnd) {
        KillTimer(g_app.hWnd, TIMER_TRAY_ACTIVATION_SETTLE);
    }

    EnsureCursorVisible("screen saver hidden");
}

void EnsureScreenSaverTopmost() {
    for (int i = 0; i < g_monitorCount; i++) {
        if (g_monitorStates[i].screenSaverActive && g_monitorStates[i].hScreenSaverWnd) {
            SetWindowPos(g_monitorStates[i].hScreenSaverWnd, HWND_TOPMOST,
                        0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
}

void FinishScreenSaverActivation(const char* reason) {
    EnsureScreenSaverTopmost();
    HideCursorForScreenSaver(reason ? reason : "screen saver activation");
}

// Power off all displays the same way the Windows "Turn off display" idle timeout does.
// Any keyboard/mouse input wakes them again. Sent through our own window rather than
// HWND_BROADCAST so a hung application cannot block the request.
void TurnOffDisplays() {
    LogMessage("Turning off displays");
    DefWindowProcW(g_app.hWnd, WM_SYSCOMMAND, SC_MONITORPOWER, 2);
}

void OpenConfigFileLocation() {
    char appDataPath[MAX_PATH];
    char configPath[MAX_PATH];
    GetAppDataPath(appDataPath, sizeof(appDataPath));
    sprintf_s(configPath, sizeof(configPath), "%s\\oled_aegis.ini", appDataPath);

    char selectCmd[MAX_PATH + 20];
    sprintf_s(selectCmd, sizeof(selectCmd), "/select,\"%s\"", configPath);
    ShellExecuteA(NULL, "open", "explorer.exe", selectCmd, NULL, SW_SHOW);
}

LRESULT CALLBACK SettingsDialogProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_ERASEBKGND:
            if (IsDarkSettingsTheme()) {
                UpdateSettingsThemeResources();
                RECT rect;
                GetClientRect(hWnd, &rect);
                FillRect((HDC)wParam, &rect, g_hSettingsBackgroundBrush);
                return 1;
            }
            break;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            if (IsDarkSettingsTheme()) {
                UpdateSettingsThemeResources();
                HDC hdc = (HDC)wParam;
                HWND hControl = (HWND)lParam;
                int controlId = hControl ? GetDlgCtrlID(hControl) : 0;
                int useControlBackground = controlId == IDC_THEME_COMBO;
                SetTextColor(hdc, g_settingsColors.text);
                SetBkColor(hdc, useControlBackground ? g_settingsColors.controlBackground : g_settingsColors.background);
                SetBkMode(hdc, useControlBackground ? OPAQUE : TRANSPARENT);
                return (LRESULT)(useControlBackground ? g_hSettingsControlBrush : g_hSettingsBackgroundBrush);
            }
            break;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            if (IsDarkSettingsTheme()) {
                UpdateSettingsThemeResources();
                HDC hdc = (HDC)wParam;
                SetTextColor(hdc, g_settingsColors.text);
                SetBkColor(hdc, g_settingsColors.controlBackground);
                SetBkMode(hdc, OPAQUE);
                return (LRESULT)g_hSettingsControlBrush;
            }
            break;
        case WM_DRAWITEM:
        {
            DRAWITEMSTRUCT* drawItem = (DRAWITEMSTRUCT*)lParam;
            if (drawItem &&
                (drawItem->CtlID == IDC_APPLY_BTN ||
                 drawItem->CtlID == IDC_CONFIG_BTN ||
                 drawItem->CtlID == IDC_CLOSE_BTN)) {
                DrawSettingsButton(drawItem);
                return TRUE;
            }
            break;
        }
        case WM_COMMAND:
        {
            int wmId = LOWORD(wParam);
            switch (wmId) {
                case IDC_APPLY_BTN:
                    ApplySettings(hWnd);
                    break;
                case IDC_CONFIG_BTN:
                    LogMessage("Settings: Opening config file location");
                    OpenConfigFileLocation();
                    break;
                case IDC_CLOSE_BTN:
                    LogMessage("Settings: Dialog closed via 'Close' button");
                    DestroyWindow(hWnd);
                    g_hSettingsDialog = NULL;
                    break;
            }
            return 0;
        }
        case WM_CLOSE:
            LogMessage("Settings: Dialog closed via WM_CLOSE");
            DestroyWindow(hWnd);
            g_hSettingsDialog = NULL;
            return 0;
        case WM_DESTROY:
            if (g_hTooltipControl) {
                DestroyWindow(g_hTooltipControl);
                g_hTooltipControl = NULL;
            }

            if (g_hSettingsFont) {
                DeleteObject(g_hSettingsFont);
                g_hSettingsFont = NULL;
            }
            return 0;
    }
    return DefWindowProc(hWnd, message, wParam, lParam);
}

void AddTooltip(HWND hParent, HWND hControl, const char* text) {
    if (!g_hTooltipControl || !hControl || !text) return;

    TOOLINFOA ti = {0};
    ti.cbSize = sizeof(TOOLINFOA);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = hParent;
    ti.uId = (UINT_PTR)hControl;
    ti.hinst = GetModuleHandle(NULL);
    ti.lpszText = (LPSTR)text;

    SendMessageA(g_hTooltipControl, TTM_ADDTOOLA, 0, (LPARAM)&ti);
}

void ShowSettingsDialog() {
    EnsureCursorVisible("settings dialog opened");

    if (g_hSettingsDialog) {
        SetForegroundWindow(g_hSettingsDialog);
        return;
    }

    // Get DPI before creating the window (use primary monitor DPI)
    HDC hdc = GetDC(NULL);
    g_settingsDpi = GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(NULL, hdc);
    if (g_settingsDpi == 0) g_settingsDpi = 96;

    // Create DPI-scaled font
    NONCLIENTMETRICSA ncm = {0};
    ncm.cbSize = sizeof(NONCLIENTMETRICSA);
    SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, sizeof(NONCLIENTMETRICSA), &ncm, 0);
    // Scale the font height for DPI
    ncm.lfMessageFont.lfHeight = MulDiv(ncm.lfMessageFont.lfHeight, g_settingsDpi, 96);
    g_hSettingsFont = CreateFontIndirectA(&ncm.lfMessageFont);

    WNDCLASSA wc = {0};
    wc.lpfnWndProc = DefWindowProc;
    wc.hInstance = GetModuleHandle(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.hIcon = g_hIconActive;
    wc.lpszClassName = "OLED Aegis Settings Dialog";
    RegisterClassA(&wc);

    HMODULE hMod = GetModuleHandle(NULL);
    g_hSettingsDialog = CreateWindowExA(0, "OLED Aegis Settings Dialog", "OLED Aegis Settings",
                                      WS_POPUP | WS_CAPTION | WS_SYSMENU,
                                      CW_USEDEFAULT, CW_USEDEFAULT,
                                      ScaleDPI(410), ScaleDPI(430),
                                      NULL, NULL, hMod, NULL);

    if (g_hSettingsDialog) {
        SetWindowLongPtr(g_hSettingsDialog, GWLP_WNDPROC, (LONG_PTR)SettingsDialogProc);

        g_hTooltipControl = CreateWindowExA(0, TOOLTIPS_CLASSA, NULL,
                                           WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                           CW_USEDEFAULT, CW_USEDEFAULT,
                                           CW_USEDEFAULT, CW_USEDEFAULT,
                                           g_hSettingsDialog, NULL, GetModuleHandle(NULL), NULL);

        // Update DPI now that we have a window
        g_settingsDpi = GetDpiForWindowCompat(g_hSettingsDialog);

        INITCOMMONCONTROLSEX icex;
        icex.dwSize = sizeof(INITCOMMONCONTROLSEX);
        icex.dwICC = ICC_UPDOWN_CLASS;
        InitCommonControlsEx(&icex);

        // Layout constants (base values at 96 DPI)
        int margin = ScaleDPI(20);
        int rowHeight = ScaleDPI(25);
        int controlHeight = ScaleDPI(20);
        int labelWidth = ScaleDPI(180);
        int editWidth = ScaleDPI(100);
        int checkboxWidth = ScaleDPI(340);
        int buttonWidth = ScaleDPI(100);
        int configBtnWidth = ScaleDPI(130);
        int buttonHeight = ScaleDPI(30);
        int buttonSpacing = ScaleDPI(10);

        int y = margin;

        HWND hTimeoutLabel = CreateWindowA("STATIC", "Idle Timeout (seconds):",
                     WS_CHILD | WS_VISIBLE,
                     margin, y, labelWidth, controlHeight, g_hSettingsDialog, NULL, hMod, NULL);
        HWND hTimeoutEdit = CreateWindowExA(0, "EDIT", "",
                     WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER,
                     margin + labelWidth, y, editWidth, controlHeight,
                     g_hSettingsDialog, (HMENU)IDC_TIMEOUT_EDIT, hMod, NULL);
        HWND hTimeoutUpDown = CreateWindowExA(0, UPDOWN_CLASS, "",
                     WS_CHILD | WS_VISIBLE | UDS_AUTOBUDDY | UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS,
                     0, 0, 0, 0, g_hSettingsDialog, NULL, hMod, hTimeoutEdit);
        SendMessage(hTimeoutUpDown, UDM_SETRANGE, 0, MAKELPARAM(MAX_IDLE_TIMEOUT_SEC, MIN_IDLE_TIMEOUT_SEC));
        y += rowHeight + ScaleDPI(5);

        HWND hIntervalLabel = CreateWindowA("STATIC", "Check Interval (ms):",
                     WS_CHILD | WS_VISIBLE,
                     margin, y, labelWidth, controlHeight, g_hSettingsDialog, NULL, hMod, NULL);
        HWND hIntervalEdit = CreateWindowExA(0, "EDIT", "",
                     WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER,
                     margin + labelWidth, y, editWidth, controlHeight,
                     g_hSettingsDialog, (HMENU)IDC_INTERVAL_EDIT, hMod, NULL);
        HWND hIntervalUpDown = CreateWindowExA(0, UPDOWN_CLASS, "",
                     WS_CHILD | WS_VISIBLE | UDS_AUTOBUDDY | UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS,
                     0, 0, 0, 0, g_hSettingsDialog, NULL, hMod, hIntervalEdit);
        SendMessage(hIntervalUpDown, UDM_SETRANGE, 0, MAKELPARAM(MAX_CHECK_INTERVAL_MS, MIN_CHECK_INTERVAL_MS));
        y += rowHeight + ScaleDPI(5);

        HWND hPixelShiftLabel = CreateWindowA("STATIC", "Pixel Shift Compensation (px):",
                     WS_CHILD | WS_VISIBLE,
                     margin, y, labelWidth, controlHeight, g_hSettingsDialog, NULL, hMod, NULL);
        HWND hPixelShiftEdit = CreateWindowExA(0, "EDIT", "",
                     WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER,
                     margin + labelWidth, y, editWidth, controlHeight,
                     g_hSettingsDialog, (HMENU)IDC_PIXELSHIFT_EDIT, hMod, NULL);
        HWND hPixelShiftUpDown = CreateWindowExA(0, UPDOWN_CLASS, "",
                     WS_CHILD | WS_VISIBLE | UDS_AUTOBUDDY | UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS,
                     0, 0, 0, 0, g_hSettingsDialog, NULL, hMod, hPixelShiftEdit);
        SendMessage(hPixelShiftUpDown, UDM_SETRANGE, 0, MAKELPARAM(MAX_PIXEL_SHIFT_COMPENSATION, MIN_PIXEL_SHIFT_COMPENSATION));
        y += rowHeight + ScaleDPI(5);

        HWND hThemeLabel = CreateWindowA("STATIC", "Settings Theme:",
                     WS_CHILD | WS_VISIBLE,
                     margin, y, labelWidth, controlHeight, g_hSettingsDialog, NULL, hMod, NULL);
        HWND hThemeCombo = CreateWindowA("COMBOBOX", "",
                     WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                     margin + labelWidth, y, ScaleDPI(130), ScaleDPI(110),
                     g_hSettingsDialog, (HMENU)IDC_THEME_COMBO, hMod, NULL);
        SendMessageA(hThemeCombo, CB_ADDSTRING, 0, (LPARAM)"Light");
        SendMessageA(hThemeCombo, CB_ADDSTRING, 0, (LPARAM)"Dark");
        SendMessageA(hThemeCombo, CB_ADDSTRING, 0, (LPARAM)"OLED");
        y += rowHeight + ScaleDPI(5);

        HWND hVideoCheck = CreateWindowA("BUTTON", "Prevent Screen Saver During Media Playback",
                     WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                     margin, y, checkboxWidth, controlHeight, g_hSettingsDialog, (HMENU)IDC_MEDIA_CHECK, hMod, NULL);
        y += rowHeight;

        HWND hTwitchCheck = CreateWindowA("BUTTON", "Allow Screen Saver During Twitch Playback",
                     WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                     margin, y, checkboxWidth, controlHeight, g_hSettingsDialog, (HMENU)IDC_TWITCH_MEDIA_CHECK, hMod, NULL);
        y += rowHeight;

        HWND hDebugCheck = CreateWindowA("BUTTON", "Debug Mode",
                     WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                     margin, y, checkboxWidth, controlHeight, g_hSettingsDialog, (HMENU)IDC_DEBUG_CHECK, hMod, NULL);
        y += rowHeight;

        HWND hStartupCheck = CreateWindowA("BUTTON", "Run at Startup",
                     WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                     margin, y, checkboxWidth, controlHeight, g_hSettingsDialog, (HMENU)IDC_STARTUP_CHECK, hMod, NULL);
        y += rowHeight + ScaleDPI(5);

        HWND hPerMonitorCheck = CreateWindowA("BUTTON", "Per-Monitor Input Detection",
                     WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                     margin, y, checkboxWidth, controlHeight, g_hSettingsDialog, (HMENU)IDC_PERMONITOR_CHECK, hMod, NULL);
        y += rowHeight + ScaleDPI(5);

        HWND hMonitorsLabel = CreateWindowA("STATIC", "Monitors:",
                     WS_CHILD | WS_VISIBLE,
                     margin, y, ScaleDPI(100), controlHeight, g_hSettingsDialog, NULL, hMod, NULL);
        y += rowHeight;

        for (int i = 0; i < g_monitorCount; i++) {
            HWND hMonitorCheck = CreateWindowA("BUTTON", g_monitors[i].displayName,
                         WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                         margin, y, checkboxWidth, controlHeight,
                         g_hSettingsDialog, (HMENU)(INT_PTR)(IDC_MONITOR_BASE + i),
                         hMod, NULL);
            if (g_hSettingsFont) SendMessageA(hMonitorCheck, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            y += rowHeight;
        }

        y += margin;
        int btnX = margin;
        HWND hApplyBtn = CreateWindowA("BUTTON", "Apply",
                     WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                     btnX, y, buttonWidth, buttonHeight, g_hSettingsDialog, (HMENU)IDC_APPLY_BTN, hMod, NULL);
        btnX += buttonWidth + buttonSpacing;

        HWND hConfigBtn = CreateWindowA("BUTTON", "Open Config File",
                     WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                     btnX, y, configBtnWidth, buttonHeight, g_hSettingsDialog, (HMENU)IDC_CONFIG_BTN, hMod, NULL);
        btnX += configBtnWidth + buttonSpacing;

        HWND hCloseBtn = CreateWindowA("BUTTON", "Close",
                     WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                     btnX, y, buttonWidth, buttonHeight, g_hSettingsDialog, (HMENU)IDC_CLOSE_BTN, hMod, NULL);

        // Calculate dialog size based on content
        int dialogWidth = margin + checkboxWidth + margin + ScaleDPI(20);  // Add extra for window borders
        int dialogHeight = y + buttonHeight + margin + ScaleDPI(40);  // Add extra for title bar and new control
        SetWindowPos(g_hSettingsDialog, NULL, 0, 0, dialogWidth, dialogHeight,
                     SWP_NOMOVE | SWP_NOZORDER);

        // Center on primary monitor
        int screenWidth = GetSystemMetrics(SM_CXSCREEN);
        int screenHeight = GetSystemMetrics(SM_CYSCREEN);
        SetWindowPos(g_hSettingsDialog, NULL,
                     (screenWidth - dialogWidth) / 2, (screenHeight - dialogHeight) / 2,
                     0, 0, SWP_NOSIZE | SWP_NOZORDER);

        // Apply font to all controls
        if (g_hSettingsFont) {
            SendMessageA(hTimeoutLabel, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hTimeoutEdit, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hTimeoutUpDown, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hIntervalLabel, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hIntervalEdit, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hIntervalUpDown, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hVideoCheck, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hTwitchCheck, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hDebugCheck, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hStartupCheck, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hPerMonitorCheck, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hPixelShiftLabel, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hPixelShiftEdit, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hPixelShiftUpDown, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hThemeLabel, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hThemeCombo, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hMonitorsLabel, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hApplyBtn, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hConfigBtn, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
            SendMessageA(hCloseBtn, WM_SETFONT, (WPARAM)g_hSettingsFont, TRUE);
        }

        // Add tooltips
        AddTooltip(g_hSettingsDialog, hTimeoutEdit,
                   "Idle timeout in seconds before the screen saver activates.");
        AddTooltip(g_hSettingsDialog, hIntervalEdit,
                   "How often to poll for user activity. (250-10000ms).");
        AddTooltip(g_hSettingsDialog, hVideoCheck,
                   "Prevent screen saver activation on monitors with visible media playback.");
        AddTooltip(g_hSettingsDialog, hTwitchCheck,
                   "Allow the screen saver to activate over Twitch browser playback, useful for Twitch Drops when you are away.");
        AddTooltip(g_hSettingsDialog, hDebugCheck,
                   "Enable debug logging to %APPDATA%\\OLED_Aegis\\oled_aegis_debug.log");
        AddTooltip(g_hSettingsDialog, hStartupCheck,
                   "Automatically start OLED Aegis when you log into Windows.");
        AddTooltip(g_hSettingsDialog, hPerMonitorCheck,
                   "Track input separately for each monitor. Allows screen saver to activate on unused monitors while you continue using others.");
        AddTooltip(g_hSettingsDialog, hPixelShiftEdit,
                   "Expand the screen saver window beyond the monitor bounds by this many pixels on each side. "
                   "Use 4-8 on QD-OLED panels (e.g. Alienware) to prevent hardware pixel shift from exposing the desktop edge. (0 = disabled)");
        AddTooltip(g_hSettingsDialog, hThemeCombo,
                   "Choose the settings window theme. OLED uses pure black surfaces.");

        // Set initial values
        char buffer[32];
        sprintf_s(buffer, 32, "%d", g_app.config.idleTimeout);
        SetDlgItemTextA(g_hSettingsDialog, IDC_TIMEOUT_EDIT, buffer);

        sprintf_s(buffer, 32, "%d", g_app.config.checkInterval);
        SetDlgItemTextA(g_hSettingsDialog, IDC_INTERVAL_EDIT, buffer);

        CheckDlgButton(g_hSettingsDialog, IDC_MEDIA_CHECK, g_app.config.mediaDetectionEnabled ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(g_hSettingsDialog, IDC_TWITCH_MEDIA_CHECK, g_app.config.allowScreenSaverDuringTwitchMedia ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(g_hSettingsDialog, IDC_DEBUG_CHECK, g_app.config.debugMode ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(g_hSettingsDialog, IDC_STARTUP_CHECK, g_app.config.startupEnabled ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(g_hSettingsDialog, IDC_PERMONITOR_CHECK, g_app.config.perMonitorInputDetection ? BST_CHECKED : BST_UNCHECKED);

        sprintf_s(buffer, 32, "%d", g_app.config.pixelShiftCompensation);
        SetDlgItemTextA(g_hSettingsDialog, IDC_PIXELSHIFT_EDIT, buffer);

        SendMessageA(hThemeCombo, CB_SETCURSEL, (WPARAM)g_app.config.uiTheme, 0);

        for (int i = 0; i < g_monitorCount; i++) {
            CheckDlgButton(g_hSettingsDialog, IDC_MONITOR_BASE + i, g_app.config.monitorsEnabled[i] ? BST_CHECKED : BST_UNCHECKED);
        }

        RefreshSettingsDialogTheme(g_hSettingsDialog);
        ShowWindow(g_hSettingsDialog, SW_SHOW);
        UpdateWindow(g_hSettingsDialog);
    }
}

void ApplySettings(HWND hWnd) {
    char buffer[32];
    GetDlgItemTextA(hWnd, IDC_TIMEOUT_EDIT, buffer, 32);
    int oldTimeout = g_app.config.idleTimeout;
    g_app.config.idleTimeout = atoi(buffer);

    GetDlgItemTextA(hWnd, IDC_INTERVAL_EDIT, buffer, 32);
    int oldInterval = g_app.config.checkInterval;
    g_app.config.checkInterval = atoi(buffer);

    int oldMedia = g_app.config.mediaDetectionEnabled;
    int oldTwitchMedia = g_app.config.allowScreenSaverDuringTwitchMedia;
    int oldDebug = g_app.config.debugMode;
    int oldStartup = g_app.config.startupEnabled;
    int oldPerMonitor = g_app.config.perMonitorInputDetection;
    int oldUiTheme = g_app.config.uiTheme;

    g_app.config.mediaDetectionEnabled = IsDlgButtonChecked(hWnd, IDC_MEDIA_CHECK) == BST_CHECKED;
    g_app.config.allowScreenSaverDuringTwitchMedia = IsDlgButtonChecked(hWnd, IDC_TWITCH_MEDIA_CHECK) == BST_CHECKED;
    g_app.config.debugMode = IsDlgButtonChecked(hWnd, IDC_DEBUG_CHECK) == BST_CHECKED;
    g_app.config.startupEnabled = IsDlgButtonChecked(hWnd, IDC_STARTUP_CHECK) == BST_CHECKED;
    g_app.config.perMonitorInputDetection = IsDlgButtonChecked(hWnd, IDC_PERMONITOR_CHECK) == BST_CHECKED;
    LRESULT selectedTheme = SendDlgItemMessageA(hWnd, IDC_THEME_COMBO, CB_GETCURSEL, 0, 0);
    if (selectedTheme != CB_ERR) {
        g_app.config.uiTheme = (int)selectedTheme;
    }

    GetDlgItemTextA(hWnd, IDC_PIXELSHIFT_EDIT, buffer, 32);
    g_app.config.pixelShiftCompensation = atoi(buffer);
    ClampConfigValues();

    for (int i = 0; i < g_monitorCount; i++) {
        int wasEnabled = g_app.config.monitorsEnabled[i];
        g_app.config.monitorsEnabled[i] = IsDlgButtonChecked(hWnd, IDC_MONITOR_BASE + i) == BST_CHECKED;
        g_monitorStates[i].enabled = g_app.config.monitorsEnabled[i];

        if (!g_app.config.monitorsEnabled[i] && g_monitorStates[i].screenSaverActive) {
            LogMessage("Disabling monitor %d which has active screen saver, hiding it", i);
            HideScreenSaverOnMonitor(i);
        }

        if (!g_app.config.monitorsEnabled[i] && wasEnabled && g_monitorStates[i].hScreenSaverWnd) {
            DestroyWindow(g_monitorStates[i].hScreenSaverWnd);
            g_monitorStates[i].hScreenSaverWnd = NULL;
            LogMessage("Destroyed screen saver window for disabled monitor %d", i);
        }
    }

    if (!IsAnyMonitorActive()) {
        g_app.screenSaverActive = 0;
        EnsureCursorVisible("no active monitors after settings");
    }

    if (!oldPerMonitor && g_app.config.perMonitorInputDetection) {
        time_t now = time(NULL);
        for (int i = 0; i < g_monitorCount; i++) {
            g_monitorStates[i].lastInputTime = now;
        }
        LogMessage("Per-monitor mode enabled: reset all monitor idle times");
    }

    SaveConfig();
    UpdateStartupRegistry();

    LogMessage("Settings applied: timeout %ds->%ds, interval %dms->%dms, media %d->%d, twitchMediaBypass %d->%d, debug %d->%d, startup %d->%d, perMonitor %d->%d, pixelShift %dpx, uiTheme %s->%s",
             oldTimeout, g_app.config.idleTimeout,
             oldInterval, g_app.config.checkInterval,
             oldMedia, g_app.config.mediaDetectionEnabled,
             oldTwitchMedia, g_app.config.allowScreenSaverDuringTwitchMedia,
             oldDebug, g_app.config.debugMode,
             oldStartup, g_app.config.startupEnabled,
             oldPerMonitor, g_app.config.perMonitorInputDetection,
             g_app.config.pixelShiftCompensation,
             GetUiThemeName(oldUiTheme), GetUiThemeName(g_app.config.uiTheme));

    if (oldUiTheme != g_app.config.uiTheme) {
        RefreshSettingsDialogTheme(hWnd);
    }

    if (oldInterval != g_app.config.checkInterval) {
        KillTimer(g_app.hWnd, TIMER_IDLE_CHECK);
        SetTimer(g_app.hWnd, TIMER_IDLE_CHECK, g_app.config.checkInterval, NULL);
        LogMessage("Timer recreated with new interval: %dms", g_app.config.checkInterval);
    }

    sprintf_s(buffer, 32, "%d", g_app.config.checkInterval);
    SetDlgItemTextA(hWnd, IDC_INTERVAL_EDIT, buffer);

    sprintf_s(buffer, 32, "%d", g_app.config.idleTimeout);
    SetDlgItemTextA(hWnd, IDC_TIMEOUT_EDIT, buffer);

    sprintf_s(buffer, 32, "%d", g_app.config.pixelShiftCompensation);
    SetDlgItemTextA(hWnd, IDC_PIXELSHIFT_EDIT, buffer);

    SendDlgItemMessageA(hWnd, IDC_THEME_COMBO, CB_SETCURSEL, (WPARAM)g_app.config.uiTheme, 0);
}

void UpdateTrayIcon(int active) {
    active = active ? 1 : 0;
    if (g_app.trayIconActive == active) {
        return;
    }

    g_app.nid.hIcon = active ? g_hIconActive : g_hIconInactive;
    lstrcpyA(g_app.nid.szTip, active ? "OLED Aegis - Active" : "OLED Aegis - Idle");
    Shell_NotifyIconA(NIM_MODIFY, (PNOTIFYICONDATAA)&g_app.nid);
    g_app.trayIconActive = active;
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_CREATE:
            memset(&g_app, 0, sizeof(g_app));
            g_app.hWnd = hWnd;
            g_app.isShuttingDown = 0;
            g_app.trayIconActive = -1;

            g_hInstanceMutex = CreateMutexW(NULL, TRUE, L"OLEDAegis_SingleInstance");
            if (GetLastError() == ERROR_ALREADY_EXISTS) {
                MessageBoxW(NULL, L"OLED Aegis is already running", L"OLED Aegis", MB_OK | MB_ICONINFORMATION);
                if (g_hInstanceMutex) {
                    CloseHandle(g_hInstanceMutex);
                    g_hInstanceMutex = NULL;
                }
                PostQuitMessage(0);
                return -1;
            }
            // Keep mutex handle open for app lifetime to maintain single-instance lock

            LoadTrayIcons();

            g_app.nid.cbSize = sizeof(NOTIFYICONDATAA);
            g_app.nid.hWnd = hWnd;
            g_app.nid.uID = 1;
            g_app.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
            g_app.nid.uCallbackMessage = WM_TRAYICON;
            g_app.nid.hIcon = g_hIconInactive;
            lstrcpyA(g_app.nid.szTip, "OLED Aegis - Idle");
            Shell_NotifyIconA(NIM_ADD, &g_app.nid);
            g_app.trayIconActive = 0;

            g_app.config.idleTimeout = DEFAULT_IDLE_TIMEOUT;
            g_app.config.checkInterval = 1000;
            g_app.config.mediaDetectionEnabled = 1;
            g_app.config.allowScreenSaverDuringTwitchMedia = 0;
            g_app.config.startupEnabled = 0;
            g_app.config.debugMode = 0;
            g_app.config.perMonitorInputDetection = 0;
            g_app.config.pixelShiftCompensation = 0;
            g_app.config.uiTheme = UI_THEME_LIGHT;
            for (int i = 0; i < MAX_MONITOR_COUNT; i++) {
                g_app.config.monitorsEnabled[i] = 1;
            }

            EnumerateMonitors();

            for (int i = 0; i < g_monitorCount; i++) {
                g_monitorStates[i].lastInputTime = time(NULL);
                g_monitorStates[i].screenSaverActive = 0;
                g_monitorStates[i].enabled = g_app.config.monitorsEnabled[i];
            }

            if (!ConfigFileExists()) {
                SaveConfig();
            }

            LoadConfig();

            for (int i = 0; i < g_monitorCount; i++) {
                g_monitorStates[i].enabled = g_app.config.monitorsEnabled[i];
            }

            UpdateStartupRegistry();

            LogMessage("Application started. Version: %s, Timeout: %ds, Media: %d, TwitchMediaBypass: %d, Debug: %d",
                     APP_VERSION_STRING, g_app.config.idleTimeout, g_app.config.mediaDetectionEnabled,
                     g_app.config.allowScreenSaverDuringTwitchMedia, g_app.config.debugMode);

            g_blackBrush = CreateSolidBrush(RGB(0, 0, 0));

            WNDCLASSW wc = {0};
            wc.lpfnWndProc = MonitorWindowProc;
            wc.hInstance = GetModuleHandle(NULL);
            wc.hbrBackground = g_blackBrush;
            wc.lpszClassName = L"OLEDAegisScreen";
            RegisterClassW(&wc);

            SetTimer(hWnd, TIMER_IDLE_CHECK, g_app.config.checkInterval, NULL);

            g_app.hDisplayStateNotify = RegisterPowerSettingNotification(hWnd, &GUID_SESSION_DISPLAY_STATUS,
                                                                         DEVICE_NOTIFY_WINDOW_HANDLE);
            if (!g_app.hDisplayStateNotify) {
                LogMessage("RegisterPowerSettingNotification failed: %lu", GetLastError());
            }

            break;

        case WM_TIMER:
            if (wParam == TIMER_TRAY_ACTIVATION_SETTLE) {
                KillTimer(hWnd, TIMER_TRAY_ACTIVATION_SETTLE);
                g_app.screenSaverActive = IsAnyMonitorActive() ? 1 : 0;
                if (g_app.screenSaverActive) {
                    FinishScreenSaverActivation("manual tray activation settled");
                }
            } else if (wParam == TIMER_DISPLAY_OFF) {
                KillTimer(hWnd, TIMER_DISPLAY_OFF);
                TurnOffDisplays();
            } else if (wParam == TIMER_IDLE_CHECK) {
                // Nothing to protect while the displays are off, and activating the screen saver
                // may send Escape to close shell overlays, which would wake them.
                if (g_app.displaysOff) {
                    break;
                }

                // Skip all processing if no monitors have screen saver enabled
                if (!IsAnyMonitorEnabled()) {
                    break;
                }

                if (g_app.config.perMonitorInputDetection) {
                    DWORD idleTime = GetIdleTime();
                    time_t now = time(NULL);
                    int mediaOnMonitor[MAX_MONITOR_COUNT] = {0};
                    UpdateMediaMonitorStates(mediaOnMonitor);

                    int inManualCooldown = 0;
                    if (g_app.isManualActivation) {
                        DWORD timeSinceActivation = GetTickCount() - g_app.manualActivationTime;
                        if (timeSinceActivation < MANUAL_ACTIVATION_COOLDOWN_MS) {
                            inManualCooldown = 1;
                        } else {
                            g_app.isManualActivation = 0;
                            g_app.manualActivationTime = 0;
                        }
                    }

                    if (idleTime < IDLE_ACTIVITY_THRESHOLD_MS && !inManualCooldown) {
                        POINT pt;
                        GetCursorPos(&pt);
                        int cursorMonitorIndex = GetMonitorIndexFromPoint(pt);

                        if (cursorMonitorIndex >= 0 && cursorMonitorIndex < g_monitorCount) {
                            g_monitorStates[cursorMonitorIndex].lastInputTime = now;
                        }

                        HWND hFg = GetForegroundWindow();
                        if (hFg) {
                            int isOledWindow = 0;
                            for (int i = 0; i < g_monitorCount; i++) {
                                if (g_monitorStates[i].hScreenSaverWnd == hFg) {
                                    isOledWindow = 1;
                                    break;
                                }
                            }

                            if (!isOledWindow) {
                                RECT rect;
                                GetWindowRect(hFg, &rect);
                                int fgMonitorIndex = GetMonitorIndexFromRect(rect);
                                if (fgMonitorIndex >= 0 && fgMonitorIndex < g_monitorCount && fgMonitorIndex != cursorMonitorIndex) {
                                    g_monitorStates[fgMonitorIndex].lastInputTime = now;
                                }
                            }
                        }
                    }

                    for (int i = 0; i < g_monitorCount; i++) {
                        if (!g_monitorStates[i].enabled) continue;

                        int idleSeconds = (int)(now - g_monitorStates[i].lastInputTime);
                        int monitorHasMedia = mediaOnMonitor[i];

                        if (!monitorHasMedia && idleSeconds >= g_app.config.idleTimeout) {
                            if (!g_monitorStates[i].screenSaverActive) {
                                LogMessage("Timer: Activating screen saver on monitor %d (idle: %ds)", i, idleSeconds);
                                ShowScreenSaverOnMonitor(i, 0);
                            }
                        } else if (g_monitorStates[i].screenSaverActive && !inManualCooldown) {
                            if (monitorHasMedia) {
                                LogMessage("Timer: Deactivating screen saver on monitor %d (media detected)", i);
                                HideScreenSaverOnMonitor(i);
                            } else if (idleSeconds < IDLE_DEACTIVATE_THRESHOLD_SEC) {
                                LogMessage("Timer: Deactivating screen saver on monitor %d (input detected)", i);
                                HideScreenSaverOnMonitor(i);
                            }
                        }
                    }

                    g_app.screenSaverActive = IsAnyMonitorActive() ? 1 : 0;

                    POINT cursorPt;
                    GetCursorPos(&cursorPt);
                    int cursorMonitorIndex = GetMonitorIndexFromPoint(cursorPt);
                    int cursorOnActiveMonitor = (cursorMonitorIndex >= 0 && cursorMonitorIndex < g_monitorCount && g_monitorStates[cursorMonitorIndex].screenSaverActive);

                    if (cursorOnActiveMonitor) {
                        HideCursorForScreenSaver("cursor on active monitor");
                    } else {
                        if (g_app.cursorHidden) {
                            EnsureCursorVisible("cursor left active monitor");
                        }
                    }

                    UpdateTrayIcon(g_app.screenSaverActive);
                } else {
                    DWORD idleTime = GetIdleTime();
                    int mediaOnMonitor[MAX_MONITOR_COUNT] = {0};
                    UpdateMediaMonitorStates(mediaOnMonitor);

                    if (idleTime > (DWORD)(g_app.config.idleTimeout * 1000)) {
                        int activatedCount = 0;

                        for (int i = 0; i < g_monitorCount; i++) {
                            if (!g_monitorStates[i].enabled) continue;

                            if (mediaOnMonitor[i]) {
                                if (g_monitorStates[i].screenSaverActive) {
                                    LogMessage("Timer: Deactivating screen saver on monitor %d (media detected)", i);
                                    HideScreenSaverOnMonitor(i);
                                }
                            } else if (!g_monitorStates[i].screenSaverActive) {
                                LogMessage("Timer: Activating screen saver on monitor %d (idle: %lums)", i, idleTime);
                                ShowScreenSaverOnMonitor(i, 0);
                                activatedCount++;
                            }
                        }

                        g_app.screenSaverActive = IsAnyMonitorActive() ? 1 : 0;

                        if (!g_app.screenSaverActive) {
                            EnsureCursorVisible("no active monitors");
                        }

                        if (activatedCount > 0) {
                            LogMessage("Activated screen saver on %d monitor(s)", activatedCount);
                        }

                        UpdateTrayIcon(g_app.screenSaverActive);
                    } else {
                        if (g_app.screenSaverActive) {
                            if (g_app.isManualActivation) {
                                DWORD timeSinceActivation = GetTickCount() - g_app.manualActivationTime;
                                if (timeSinceActivation < MANUAL_ACTIVATION_COOLDOWN_MS) {
                                    LogMessage("Timer: Skipping deactivation (manual cooldown: %lums/%dms)",
                                             timeSinceActivation, MANUAL_ACTIVATION_COOLDOWN_MS);
                                } else {
                                    if (idleTime < IDLE_DEACTIVATE_THRESHOLD_MS) {
                                        LogMessage("Timer: Deactivating screen saver (new input detected after cooldown)");
                                        HideScreenSaver();
                                        UpdateTrayIcon(0);
                                    }
                                }
                            } else {
                                LogMessage("Timer: Deactivating screen saver (idle: %lums)", idleTime);
                                HideScreenSaver();
                                UpdateTrayIcon(0);
                            }
                        }
                    }
                }

                // Ensure screen saver windows stay on top, but avoid a SetWindowPos loop every tick.
                static DWORD lastTopmostRefresh = 0;
                if (g_app.screenSaverActive) {
                    DWORD nowTick = GetTickCount();
                    if ((DWORD)(nowTick - lastTopmostRefresh) >= TOPMOST_REFRESH_INTERVAL_MS) {
                        EnsureScreenSaverTopmost();
                        lastTopmostRefresh = nowTick;
                    }
                } else {
                    lastTopmostRefresh = 0;
                }
            }
            break;

        case WM_POWERBROADCAST:
            if (wParam == PBT_POWERSETTINGCHANGE && lParam) {
                POWERBROADCAST_SETTING* setting = (POWERBROADCAST_SETTING*)lParam;
                if (IsEqualGUID(&setting->PowerSetting, &GUID_SESSION_DISPLAY_STATUS) &&
                    setting->DataLength >= sizeof(DWORD)) {
                    DWORD displayState = *(DWORD*)setting->Data;
                    g_app.displaysOff = (displayState == PowerMonitorOff);
                    LogMessage("Display power state changed: %lu (0=off, 1=on, 2=dimmed)", displayState);
                }
            }
            return TRUE;

        case WM_DISPLAYCHANGE:
            LogMessage("Display configuration changed - re-enumerating monitors");

            // Destroy all screen saver windows first
            for (int i = 0; i < MAX_MONITOR_COUNT; i++) {
                if (g_monitorStates[i].hScreenSaverWnd) {
                    DestroyWindow(g_monitorStates[i].hScreenSaverWnd);
                    g_monitorStates[i].hScreenSaverWnd = NULL;
                }
                g_monitorStates[i].screenSaverActive = 0;
            }
            g_app.screenSaverActive = 0;
            UpdateTrayIcon(0);

            EnsureCursorVisible("display configuration changed");

            // Re-enumerate monitors to detect added/removed displays
            int oldMonitorCount = g_monitorCount;
            EnumerateMonitors();

            // Load config to get per-device settings
            LoadConfig();

            // Reinitialize monitor states
            time_t now = time(NULL);
            for (int i = 0; i < g_monitorCount; i++) {
                g_monitorStates[i].lastInputTime = now;
                g_monitorStates[i].screenSaverActive = 0;
                g_monitorStates[i].enabled = g_app.config.monitorsEnabled[i];
                g_monitorStates[i].hScreenSaverWnd = NULL;
            }

            // If settings dialog is open, close and reopen to refresh monitor list
            if (g_hSettingsDialog) {
                LogMessage("Refreshing settings dialog for new monitor configuration");
                DestroyWindow(g_hSettingsDialog);
                g_hSettingsDialog = NULL;
                ShowSettingsDialog();
            }

            LogMessage("Monitor configuration updated: %d -> %d monitors", oldMonitorCount, g_monitorCount);
            break;

        case WM_TRAYICON:
            if (lParam == WM_RBUTTONUP) {
                LogMessage("User: Right-clicked tray icon - opening context menu");
                POINT pt;
                GetCursorPos(&pt);
                SetForegroundWindow(hWnd);
                g_app.trayMenuActive = 1;
                EnsureCursorVisible("tray menu opened");

                HMENU hMenu = CreatePopupMenu();
                AppendMenuA(hMenu, MF_STRING, IDM_DISPLAY_OFF, "Turn Off Displays");
                AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
                AppendMenuA(hMenu, MF_STRING, IDM_SETTINGS, "Settings...");
                AppendMenuA(hMenu, MF_SEPARATOR, 0, NULL);
                AppendMenuA(hMenu, MF_STRING, IDM_EXIT, "Exit");

                TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hWnd, NULL);
                DestroyMenu(hMenu);
                g_app.trayMenuActive = 0;
                EnsureCursorVisible("tray menu closed");
            } else if (lParam == WM_LBUTTONUP) {
                if (g_hSettingsDialog) {
                    EnsureCursorVisible("tray icon clicked");
                    LogMessage("User: Left-clicked tray icon - settings dialog already open, bringing to foreground");
                    SetForegroundWindow(g_hSettingsDialog);
                } else {
                    if (g_app.screenSaverActive) {
                        LogMessage("User: Left-clicked tray icon - deactivating screen saver");
                        HideScreenSaver();
                        UpdateTrayIcon(0);
                    } else {
                        LogMessage("User: Left-clicked tray icon - activating screen saver (manual)");
                        ShowScreenSaver(1);
                        UpdateTrayIcon(g_app.screenSaverActive);
                        if (g_app.screenSaverActive) {
                            FinishScreenSaverActivation("manual tray activation");
                            SetTimer(hWnd, TIMER_TRAY_ACTIVATION_SETTLE, TRAY_ACTIVATION_SETTLE_MS, NULL);
                        }
                    }
                }
            }
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case IDM_DISPLAY_OFF:
                    LogMessage("User: Selected 'Turn Off Displays' from tray menu");
                    SetTimer(hWnd, TIMER_DISPLAY_OFF, DISPLAY_OFF_DELAY_MS, NULL);
                    break;
                case IDM_SETTINGS:
                    LogMessage("User: Selected 'Settings' from tray menu");
                    ShowSettingsDialog();
                    break;
                case IDM_EXIT:
                    LogMessage("User: Selected 'Exit' from tray menu - shutting down");
                    HideScreenSaver();
                    Shell_NotifyIconA(NIM_DELETE, &g_app.nid);
                    PostQuitMessage(0);
                    break;
            }
            break;

        case WM_DESTROY:
            LogMessage("Application shutting down");

            if (g_app.hDisplayStateNotify) {
                UnregisterPowerSettingNotification(g_app.hDisplayStateNotify);
                g_app.hDisplayStateNotify = NULL;
            }

            EnsureCursorVisible("shutdown");

            for (int i = 0; i < MAX_MONITOR_COUNT; i++) {
                if (g_monitorStates[i].hScreenSaverWnd) {
                    DestroyWindow(g_monitorStates[i].hScreenSaverWnd);
                    g_monitorStates[i].hScreenSaverWnd = NULL;
                }
                g_monitorStates[i].screenSaverActive = 0;
            }

            Shell_NotifyIconA(NIM_DELETE, &g_app.nid);

            if (g_hSettingsDialog) {
                DestroyWindow(g_hSettingsDialog);
                g_hSettingsDialog = NULL;
            }

            if (g_logFile) {
                fclose(g_logFile);
                g_logFile = NULL;
            }

            if (g_blackBrush) {
                DeleteObject(g_blackBrush);
                g_blackBrush = NULL;
            }

            DeleteSettingsThemeBrushes();

            // Note: Icons loaded via LoadIcon from resources don't need DestroyIcon
            g_hIconActive = NULL;
            g_hIconInactive = NULL;

            if (g_hInstanceMutex) {
                CloseHandle(g_hInstanceMutex);
                g_hInstanceMutex = NULL;
            }

            PostQuitMessage(0);
            break;

        default:
            return DefWindowProc(hWnd, message, wParam, lParam);
    }
    return 0;
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    SetProcessDPIAware();

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"OLEDAegisWindow";

    RegisterClassW(&wc);

    CreateWindowExW(0, L"OLEDAegisWindow", APP_NAME, 0, 0, 0, 0, 0, NULL, NULL, hInstance, NULL);

    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    return (int)msg.wParam;
}
