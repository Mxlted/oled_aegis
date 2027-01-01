#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <time.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <commctrl.h>
#include <powerbase.h>
#include <psapi.h>
#include <dwmapi.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include "ui.h"
#include "version.h"
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "dwmapi.lib")

// Load version 6 of the common controls: modern control behavior and NM_CUSTOMDRAW for buttons.
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' " \
    "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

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
#define IDC_THEME_BASE          1012  // Theme options: IDC_THEME_BASE + UI_THEME_*
#define IDC_DISPLAY_OFF_CHECK   1015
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

// Settings window layout (pixels at 96 DPI)
#define SETTINGS_WIDTH          520     // Client width without a scroll bar
#define SETTINGS_MARGIN         24
#define SETTINGS_ROW_PADDING    12      // Space between a row's edge and its content
#define SETTINGS_ROW_GAP        4       // Space around each row inside its card
#define SETTINGS_NUMBER_WIDTH   124
#define SETTINGS_EDIT_WIDTH     46
#define SETTINGS_THEME_WIDTH    192
#define SETTINGS_FOOTER_HEIGHT  64
#define SETTINGS_SCROLL_LINE    48
#define SETTINGS_TEXT_MAX       160
#define MAX_SETTINGS_ROWS       (MAX_MONITOR_COUNT + 10)
#define MAX_SETTINGS_CARDS      4
#define SETTINGS_DIALOG_CLASS   L"OLEDAegisSettings"
#define SETTINGS_PANEL_CLASS    L"OLEDAegisSettingsPanel"

// Device name prefix for display devices (e.g., "\\.\DISPLAY1")
#define DEVICE_NAME_PREFIX      "\\\\.\\"
#define DEVICE_NAME_PREFIX_LEN  4

static char g_logFilePath[MAX_PATH];
static FILE* g_logFile = NULL;
static char g_appDataPath[MAX_PATH];
static int g_appDataPathInitialized = 0;

void ApplySettings(HWND hWnd);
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
    int turnOffDisplaysWhenIdle;    // Power off all displays on idle instead of showing the screen saver
    int uiTheme;
} Config;

typedef enum {
    ROW_TOGGLE,
    ROW_NUMBER,
    ROW_THEME
} SettingsRowKind;

typedef struct {
    SettingsRowKind kind;
    int controlId;
    const WCHAR* section;       // Starts a new card with this heading when not NULL
    const WCHAR* text;          // "Title\nDescription"
    size_t configOffset;        // Offset of the int in Config that this row edits
    int minValue;               // ROW_NUMBER only, as are the fields below
    int maxValue;
    int step;
    const WCHAR* unit;
} SettingsRowDef;

typedef struct {
    SettingsRowDef def;
    HWND hHeading;
    HWND hLabel;
    HWND hControl;
    HWND hSpinner;
    HWND hOptions[UI_THEME_MAX + 1];
    RECT rect;                  // Content coordinates (before scrolling)
    RECT fieldRect;
} SettingsRow;

typedef struct {
    HWND hPanel;                // Scrollable child that holds the rows
    HWND hConfig;
    HWND hApply;
    HWND hClose;
    HWND hLastFocus;
    HFONT hBodyFont;
    HFONT hCaptionFont;
    HFONT hHeadingFont;
    HFONT hGlyphFont;
    HBRUSH hWindowBrush;
    HBRUSH hFieldBrush;
    UiPalette palette;
    SettingsRow rows[MAX_SETTINGS_ROWS];
    int rowCount;
    RECT cards[MAX_SETTINGS_CARDS];
    int cardCount;
    int titleHeight;
    int captionHeight;
    int contentHeight;
    int scrollPos;
    int wheelDelta;             // Fraction of a wheel step not yet scrolled
    int isPopulating;           // Ignore change notifications while controls are being filled
} SettingsWindow;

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
    DWORD displayIdleStart;         // Earliest tick the display-off countdown may start from
    HPOWERNOTIFY hDisplayStateNotify;
} AppState;

static AppState g_app;
static HANDLE g_hInstanceMutex = NULL;  // Single-instance mutex (kept for app lifetime)

static UINT g_settingsDpi = 96;
static HBRUSH g_blackBrush = NULL;
static HWND g_hSettingsDialog = NULL;
static HICON g_hIconActive = NULL;
static HICON g_hIconInactive = NULL;
static SettingsWindow g_settings;
static int g_monitorCount = 0;
static int g_currentMonitorIndex = 0;
static MonitorInfo g_monitors[MAX_MONITOR_COUNT];
static MonitorState g_monitorStates[MAX_MONITOR_COUNT];

int ClampInt(int value, int minValue, int maxValue) {
    if (value < minValue) return minValue;
    if (value > maxValue) return maxValue;
    return value;
}

void ClampConfigValues(Config* config) {
    config->idleTimeout = ClampInt(config->idleTimeout, MIN_IDLE_TIMEOUT_SEC, MAX_IDLE_TIMEOUT_SEC);
    config->checkInterval = ClampInt(config->checkInterval, MIN_CHECK_INTERVAL_MS, MAX_CHECK_INTERVAL_MS);
    config->pixelShiftCompensation = ClampInt(
        config->pixelShiftCompensation,
        MIN_PIXEL_SHIFT_COMPENSATION,
        MAX_PIXEL_SHIFT_COMPENSATION
    );

    config->mediaDetectionEnabled = config->mediaDetectionEnabled ? 1 : 0;
    config->startupEnabled = config->startupEnabled ? 1 : 0;
    config->debugMode = config->debugMode ? 1 : 0;
    config->perMonitorInputDetection = config->perMonitorInputDetection ? 1 : 0;
    config->allowScreenSaverDuringTwitchMedia = config->allowScreenSaverDuringTwitchMedia ? 1 : 0;
    config->turnOffDisplaysWhenIdle = config->turnOffDisplaysWhenIdle ? 1 : 0;
    config->uiTheme = ClampInt(config->uiTheme, UI_THEME_LIGHT, UI_THEME_MAX);
}

int IsAppUiActive() {
    return g_app.trayMenuActive || g_hSettingsDialog != NULL;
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
                } else if (strcmp(key, "turnOffDisplaysWhenIdle") == 0) {
                    g_app.config.turnOffDisplaysWhenIdle = atoi(value);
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

    ClampConfigValues(&g_app.config);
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
        fprintf(f, "turnOffDisplaysWhenIdle=%d\n", g_app.config.turnOffDisplaysWhenIdle);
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
        // Turning off displays affects every monitor, including ones without the screen saver.
        for (int i = 0; i < g_monitorCount; i++) {
            mediaOnMonitor[i] = (g_monitorStates[i].enabled || g_app.config.turnOffDisplaysWhenIdle) ? 1 : 0;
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
    g_app.displayIdleStart = GetTickCount();
    DefWindowProcW(g_app.hWnd, WM_SYSCOMMAND, SC_MONITORPOWER, 2);
}

// Idle handling for turnOffDisplaysWhenIdle. Returns 1 if the displays were told to turn off.
// Like the Windows timeout, the countdown restarts after media stops, and after the displays wake
// without input (for example for a notification), so they never blank again right away.
int TurnOffDisplaysIfIdle() {
    int mediaOnMonitor[MAX_MONITOR_COUNT];
    DWORD now = GetTickCount();

    // Displays can only be turned off together, so media on any monitor keeps all of them on
    if (UpdateMediaMonitorStates(mediaOnMonitor)) {
        g_app.displayIdleStart = now;
        return 0;
    }

    DWORD idleTime = min(GetIdleTime(), now - g_app.displayIdleStart);
    if (idleTime < (DWORD)g_app.config.idleTimeout * 1000) return 0;

    LogMessage("Timer: Idle timeout reached (idle: %lums)", idleTime);
    TurnOffDisplays();
    return 1;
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

// ---------------------------------------------------------------------------------------------
// Settings window
//
// The window is a list of rows described by SettingsRowDef. Every row is a real Win32 control
// (check box, radio button, edit, up-down), so keyboard and screen reader behavior comes from
// Windows; only the painting is custom. Rows live in a scrollable child panel above a fixed footer.
// ---------------------------------------------------------------------------------------------

static const SettingsRowDef g_idleRows[] = {
    { ROW_NUMBER, IDC_TIMEOUT_EDIT, L"When idle",
      L"Idle timeout\nTime without input before monitors go dark",
      offsetof(Config, idleTimeout), MIN_IDLE_TIMEOUT_SEC, MAX_IDLE_TIMEOUT_SEC, 5, L"sec" },
    { ROW_TOGGLE, IDC_DISPLAY_OFF_CHECK, NULL,
      L"Turn off displays\nPower off all monitors instead of showing a black screen",
      offsetof(Config, turnOffDisplaysWhenIdle) },
    { ROW_TOGGLE, IDC_PERMONITOR_CHECK, NULL,
      L"Track input per monitor\nLet unused monitors go dark while you work on another",
      offsetof(Config, perMonitorInputDetection) },
    { ROW_TOGGLE, IDC_MEDIA_CHECK, NULL,
      L"Pause during media playback\nKeep a monitor on while media is playing on it",
      offsetof(Config, mediaDetectionEnabled) },
    { ROW_TOGGLE, IDC_TWITCH_MEDIA_CHECK, NULL,
      L"Ignore Twitch playback\nLet monitors go dark over Twitch, useful for Drops",
      offsetof(Config, allowScreenSaverDuringTwitchMedia) },
};

static const SettingsRowDef g_appRows[] = {
    { ROW_TOGGLE, IDC_STARTUP_CHECK, L"App",
      L"Run at startup\nStart OLED Aegis when you sign in to Windows",
      offsetof(Config, startupEnabled) },
    { ROW_THEME, IDC_THEME_BASE, NULL,
      L"Theme\nOLED uses pure black surfaces",
      offsetof(Config, uiTheme) },
    { ROW_NUMBER, IDC_PIXELSHIFT_EDIT, L"Advanced",
      L"Pixel shift compensation\nCovers exposed edges. Try 4\x2013" L"8 on QD-OLED panels",
      offsetof(Config, pixelShiftCompensation), MIN_PIXEL_SHIFT_COMPENSATION, MAX_PIXEL_SHIFT_COMPENSATION, 1, L"px" },
    { ROW_NUMBER, IDC_INTERVAL_EDIT, NULL,
      L"Check interval\nHow often to check for input and media",
      offsetof(Config, checkInterval), MIN_CHECK_INTERVAL_MS, MAX_CHECK_INTERVAL_MS, 250, L"ms" },
    { ROW_TOGGLE, IDC_DEBUG_CHECK, NULL,
      L"Debug logging\nWrites oled_aegis_debug.log next to the config file",
      offsetof(Config, debugMode) },
};

static const WCHAR* const g_themeNames[UI_THEME_MAX + 1] = { L"Light", L"Dark", L"OLED" };

static int* ConfigField(Config* config, const SettingsRow* row) {
    return (int*)((char*)config + row->def.configOffset);
}

static SettingsRow* FindSettingsRow(HWND hControl) {
    for (int i = 0; i < g_settings.rowCount; i++) {
        SettingsRow* row = &g_settings.rows[i];
        if (row->hControl == hControl || row->hSpinner == hControl || row->hLabel == hControl) return row;
        for (int option = 0; option <= UI_THEME_MAX; option++) {
            if (row->hOptions[option] && row->hOptions[option] == hControl) return row;
        }
    }
    return NULL;
}

// Row rectangles are stored in content coordinates; convert to panel client coordinates.
static RECT ScrolledRect(const RECT* contentRect) {
    RECT rect = *contentRect;
    OffsetRect(&rect, 0, -g_settings.scrollPos);
    return rect;
}

// The focus ring only appears for keyboard users, following the system's UI state.
static int ShouldDrawFocus(HWND hControl) {
    return GetFocus() == hControl && !(SendMessageW(hControl, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
}

static void DrawFocusRing(UiCanvas* canvas, const RECT* rect, int radius, COLORREF fill) {
    UiRoundRect(canvas, rect, radius, fill, g_settings.palette.text, ScaleDPI(2));
}

// Row text is "Title\nDescription". Keeping both in the control text lets screen readers announce both.
static void DrawRowText(UiCanvas* canvas, HWND hControl, RECT rect, int enabled) {
    const UiPalette* palette = &g_settings.palette;
    const UINT format = DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS;
    WCHAR text[SETTINGS_TEXT_MAX];
    GetWindowTextW(hControl, text, SETTINGS_TEXT_MAX);

    WCHAR* description = wcschr(text, L'\n');
    if (description) *description++ = L'\0';

    rect.top += (rect.bottom - rect.top - g_settings.titleHeight - g_settings.captionHeight) / 2;
    UiDrawText(canvas->hdc, g_settings.hBodyFont, enabled ? palette->text : palette->textDisabled,
               text, -1, &rect, format);

    if (description) {
        rect.top += g_settings.titleHeight;
        UiDrawText(canvas->hdc, g_settings.hCaptionFont, enabled ? palette->textSecondary : palette->textDisabled,
                   description, -1, &rect, format);
    }
}

static void DrawToggleRow(UiCanvas* canvas, HWND hControl, UINT state) {
    const UiPalette* palette = &g_settings.palette;
    RECT rect = canvas->rect;
    int enabled = !(state & CDIS_DISABLED);
    int checked = SendMessageW(hControl, BM_GETCHECK, 0, 0) == BST_CHECKED;

    COLORREF background = palette->card;
    if (state & CDIS_SELECTED) {
        background = palette->pressed;
    } else if (state & CDIS_HOT) {
        background = palette->hover;
    }

    UiFillRect(canvas, &rect, palette->card);
    if (ShouldDrawFocus(hControl)) {
        DrawFocusRing(canvas, &rect, ScaleDPI(5), background);
    } else if (background != palette->card) {
        UiRoundRect(canvas, &rect, ScaleDPI(5), background, background, 0);
    }

    RECT track;
    track.right = rect.right - ScaleDPI(SETTINGS_ROW_PADDING);
    track.left = track.right - ScaleDPI(40);
    track.top = rect.top + (rect.bottom - rect.top - ScaleDPI(20)) / 2;
    track.bottom = track.top + ScaleDPI(20);

    COLORREF outline = enabled ? palette->outline : palette->textDisabled;
    COLORREF knob = outline;
    if (checked) {
        COLORREF fill = enabled ? palette->accent : palette->textDisabled;
        UiRoundRect(canvas, &track, ScaleDPI(10), fill, fill, 0);
        knob = enabled ? palette->onAccent : palette->card;
    } else {
        UiRoundRect(canvas, &track, ScaleDPI(10), background, outline, max(1, ScaleDPI(1)));
    }

    int inset = ScaleDPI(4);
    int knobSize = track.bottom - track.top - 2 * inset;
    RECT knobRect;
    knobRect.left = checked ? track.right - inset - knobSize : track.left + inset;
    knobRect.right = knobRect.left + knobSize;
    knobRect.top = track.top + inset;
    knobRect.bottom = knobRect.top + knobSize;
    UiRoundRect(canvas, &knobRect, knobSize, knob, knob, 0);

    RECT textRect = rect;
    textRect.left += ScaleDPI(SETTINGS_ROW_PADDING);
    textRect.right = track.left - ScaleDPI(SETTINGS_ROW_PADDING);
    DrawRowText(canvas, hControl, textRect, enabled);
}

static void DrawThemeOption(UiCanvas* canvas, HWND hControl, UINT state) {
    const UiPalette* palette = &g_settings.palette;
    RECT rect = canvas->rect;
    int checked = SendMessageW(hControl, BM_GETCHECK, 0, 0) == BST_CHECKED;

    COLORREF background = palette->field;
    if (checked) {
        background = palette->accent;
    } else if (state & CDIS_SELECTED) {
        background = palette->pressed;
    } else if (state & CDIS_HOT) {
        background = palette->hover;
    }

    UiFillRect(canvas, &rect, palette->field);
    if (ShouldDrawFocus(hControl)) {
        DrawFocusRing(canvas, &rect, ScaleDPI(4), background);
    } else {
        UiRoundRect(canvas, &rect, ScaleDPI(4), background, background, 0);
    }

    WCHAR text[SETTINGS_TEXT_MAX];
    GetWindowTextW(hControl, text, SETTINGS_TEXT_MAX);
    UiDrawText(canvas->hdc, g_settings.hBodyFont, checked ? palette->onAccent : palette->text, text, -1, &rect,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

static void DrawFooterButton(UiCanvas* canvas, HWND hControl, UINT state) {
    const UiPalette* palette = &g_settings.palette;
    RECT rect = canvas->rect;
    int enabled = !(state & CDIS_DISABLED);
    int isPrimary = hControl == g_settings.hApply && enabled;

    COLORREF fill = isPrimary ? palette->accent : palette->card;
    if (state & CDIS_SELECTED) {
        fill = isPrimary ? palette->accentPressed : palette->pressed;
    } else if (state & CDIS_HOT) {
        fill = isPrimary ? palette->accentHover : palette->hover;
    }

    COLORREF border = isPrimary ? fill : (enabled ? palette->outline : palette->divider);
    COLORREF textColor = isPrimary ? palette->onAccent : (enabled ? palette->text : palette->textDisabled);

    UiFillRect(canvas, &rect, palette->window);
    if (ShouldDrawFocus(hControl)) {
        DrawFocusRing(canvas, &rect, ScaleDPI(5), fill);
    } else {
        UiRoundRect(canvas, &rect, ScaleDPI(5), fill, border, max(1, ScaleDPI(1)));
    }

    WCHAR text[SETTINGS_TEXT_MAX];
    GetWindowTextW(hControl, text, SETTINGS_TEXT_MAX);
    UiDrawText(canvas->hdc, g_settings.hBodyFont, textColor, text, -1, &rect,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

static LRESULT HandleSettingsButtonDraw(const NMCUSTOMDRAW* draw) {
    if (draw->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;

    HWND hControl = draw->hdr.hwndFrom;
    RECT rect;
    GetClientRect(hControl, &rect);

    UiCanvas canvas;
    if (!UiBeginCanvas(&canvas, draw->hdc, &rect)) return CDRF_DODEFAULT;

    SettingsRow* row = FindSettingsRow(hControl);
    if (!row) {
        DrawFooterButton(&canvas, hControl, draw->uItemState);
    } else if (row->def.kind == ROW_THEME) {
        DrawThemeOption(&canvas, hControl, draw->uItemState);
    } else {
        DrawToggleRow(&canvas, hControl, draw->uItemState);
    }

    UiEndCanvas(&canvas);
    return CDRF_SKIPDEFAULT;
}

// Keeps the native up-down behavior (auto-repeat, acceleration, buddy updates) and replaces its painting.
static LRESULT CALLBACK SpinnerSubclassProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam,
                                            UINT_PTR subclassId, DWORD_PTR refData) {
    switch (message) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            RECT rect;
            GetClientRect(hWnd, &rect);

            POINT cursor;
            GetCursorPos(&cursor);
            int isHot = WindowFromPoint(cursor) == hWnd;
            ScreenToClient(hWnd, &cursor);

            UiCanvas canvas;
            if (UiBeginCanvas(&canvas, hdc, &rect)) {
                const UiPalette* palette = &g_settings.palette;
                UiFillRect(&canvas, &rect, palette->field);

                for (int half = 0; half < 2; half++) {
                    RECT button = rect;
                    int middle = (rect.top + rect.bottom) / 2;
                    if (half == 0) button.bottom = middle; else button.top = middle;

                    if (isHot && PtInRect(&button, cursor)) {
                        COLORREF fill = GetCapture() == hWnd ? palette->pressed : palette->hover;
                        UiRoundRect(&canvas, &button, ScaleDPI(3), fill, fill, 0);
                    }

                    WCHAR glyph = half == 0 ? UI_GLYPH_CHEVRON_UP : UI_GLYPH_CHEVRON_DOWN;
                    UiDrawText(canvas.hdc, g_settings.hGlyphFont, palette->text, &glyph, 1, &button,
                               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
                UiEndCanvas(&canvas);
            }
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        {
            LRESULT result = DefSubclassProc(hWnd, message, wParam, lParam);
            InvalidateRect(hWnd, NULL, FALSE);
            return result;
        }

        case WM_NCDESTROY:
            RemoveWindowSubclass(hWnd, SpinnerSubclassProc, subclassId);
            break;
    }
    return DefSubclassProc(hWnd, message, wParam, lParam);
}

static void PaintSettingsPanel(HWND hPanel) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hPanel, &ps);
    RECT client;
    GetClientRect(hPanel, &client);

    UiCanvas canvas;
    if (UiBeginCanvas(&canvas, hdc, &client)) {
        const UiPalette* palette = &g_settings.palette;
        int hairline = max(1, ScaleDPI(1));
        UiFillRect(&canvas, &client, palette->window);

        for (int i = 0; i < g_settings.cardCount; i++) {
            RECT card = ScrolledRect(&g_settings.cards[i]);
            UiRoundRect(&canvas, &card, ScaleDPI(8), palette->card, palette->divider, hairline);
        }

        for (int i = 0; i < g_settings.rowCount; i++) {
            const SettingsRow* row = &g_settings.rows[i];
            RECT rect = ScrolledRect(&row->rect);

            if (!row->def.section) {
                RECT divider = rect;
                divider.left += ScaleDPI(SETTINGS_ROW_PADDING);
                divider.right -= ScaleDPI(SETTINGS_ROW_PADDING);
                divider.top -= ScaleDPI(SETTINGS_ROW_GAP) + hairline;
                divider.bottom = divider.top + hairline;
                UiFillRect(&canvas, &divider, palette->divider);
            }

            if (row->def.kind == ROW_TOGGLE) continue;

            RECT field = ScrolledRect(&row->fieldRect);
            int focused = row->def.kind == ROW_NUMBER && GetFocus() == row->hControl;
            UiRoundRect(&canvas, &field, ScaleDPI(5), palette->field,
                        focused ? palette->accent : palette->outline, focused ? ScaleDPI(2) : hairline);

            if (row->def.kind == ROW_NUMBER) {
                field.left += ScaleDPI(SETTINGS_EDIT_WIDTH + 14);
                UiDrawText(canvas.hdc, g_settings.hCaptionFont, palette->textSecondary, row->def.unit, -1, &field,
                           DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }
        UiEndCanvas(&canvas);
    }
    EndPaint(hPanel, &ps);
}

static void ReadSettingsControls(Config* config) {
    for (int i = 0; i < g_settings.rowCount; i++) {
        SettingsRow* row = &g_settings.rows[i];
        int* field = ConfigField(config, row);

        switch (row->def.kind) {
            case ROW_TOGGLE:
                *field = SendMessageW(row->hControl, BM_GETCHECK, 0, 0) == BST_CHECKED;
                break;
            case ROW_NUMBER:
                *field = (int)GetDlgItemInt(g_settings.hPanel, row->def.controlId, NULL, FALSE);
                break;
            case ROW_THEME:
                for (int theme = 0; theme <= UI_THEME_MAX; theme++) {
                    if (SendMessageW(row->hOptions[theme], BM_GETCHECK, 0, 0) == BST_CHECKED) *field = theme;
                }
                break;
        }
    }
    ClampConfigValues(config);
}

// Enables Apply only when there is something to apply, and settings only when they have an effect.
static void UpdateSettingsState(void) {
    Config edited = g_app.config;
    ReadSettingsControls(&edited);

    EnableWindow(GetDlgItem(g_settings.hPanel, IDC_TWITCH_MEDIA_CHECK), edited.mediaDetectionEnabled);
    EnableWindow(GetDlgItem(g_settings.hPanel, IDC_PERMONITOR_CHECK), !edited.turnOffDisplaysWhenIdle);

    int isDirty = memcmp(&edited, &g_app.config, sizeof(edited)) != 0;
    if (!isDirty && GetFocus() == g_settings.hApply) {
        SetFocus(g_settings.hClose);  // Never leave keyboard focus on a disabled button
    }
    EnableWindow(g_settings.hApply, isDirty);
}

static void WriteSettingsControls(void) {
    g_settings.isPopulating = 1;
    for (int i = 0; i < g_settings.rowCount; i++) {
        SettingsRow* row = &g_settings.rows[i];
        int value = *ConfigField(&g_app.config, row);

        switch (row->def.kind) {
            case ROW_TOGGLE:
                SendMessageW(row->hControl, BM_SETCHECK, value ? BST_CHECKED : BST_UNCHECKED, 0);
                break;
            case ROW_NUMBER:
                SetDlgItemInt(g_settings.hPanel, row->def.controlId, (UINT)value, FALSE);
                break;
            case ROW_THEME:
                CheckRadioButton(g_settings.hPanel, IDC_THEME_BASE, IDC_THEME_BASE + UI_THEME_MAX,
                                 IDC_THEME_BASE + value);
                break;
        }
    }
    g_settings.isPopulating = 0;
    UpdateSettingsState();
}

static void ScrollSettingsTo(int position) {
    RECT client;
    GetClientRect(g_settings.hPanel, &client);
    position = ClampInt(position, 0, max(0, g_settings.contentHeight - client.bottom));
    if (position == g_settings.scrollPos) return;

    int delta = g_settings.scrollPos - position;
    g_settings.scrollPos = position;
    SetScrollPos(g_settings.hPanel, SB_VERT, position, TRUE);
    ScrollWindowEx(g_settings.hPanel, 0, delta, NULL, NULL, NULL, NULL, SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    UpdateWindow(g_settings.hPanel);
}

static void ScrollFocusedSettingIntoView(void) {
    SettingsRow* row = FindSettingsRow(GetFocus());
    if (!row) return;

    RECT client;
    GetClientRect(g_settings.hPanel, &client);
    int margin = ScaleDPI(SETTINGS_MARGIN);
    int top = row->rect.top - margin;
    if (row->def.section) top -= g_settings.titleHeight + margin;

    if (top < g_settings.scrollPos) {
        ScrollSettingsTo(top);
    } else if (row->rect.bottom + margin > g_settings.scrollPos + client.bottom) {
        ScrollSettingsTo(row->rect.bottom + margin - client.bottom);
    }
}

static void HandleSettingsScroll(int request) {
    SCROLLINFO info = {0};
    info.cbSize = sizeof(info);
    info.fMask = SIF_ALL;
    GetScrollInfo(g_settings.hPanel, SB_VERT, &info);

    int position = g_settings.scrollPos;
    switch (request) {
        case SB_LINEUP:     position -= ScaleDPI(SETTINGS_SCROLL_LINE); break;
        case SB_LINEDOWN:   position += ScaleDPI(SETTINGS_SCROLL_LINE); break;
        case SB_PAGEUP:     position -= (int)info.nPage; break;
        case SB_PAGEDOWN:   position += (int)info.nPage; break;
        case SB_TOP:        position = 0; break;
        case SB_BOTTOM:     position = g_settings.contentHeight; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            position = info.nTrackPos;
            break;
    }
    ScrollSettingsTo(position);
}

static LRESULT CALLBACK SettingsPanelProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            PaintSettingsPanel(hWnd);
            return 0;

        case WM_CTLCOLORSTATIC:
            SetTextColor((HDC)wParam, g_settings.palette.text);
            SetBkColor((HDC)wParam, g_settings.palette.window);
            return (LRESULT)g_settings.hWindowBrush;

        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)wParam, g_settings.palette.text);
            SetBkColor((HDC)wParam, g_settings.palette.field);
            return (LRESULT)g_settings.hFieldBrush;

        case WM_DRAWITEM:
        {
            const DRAWITEMSTRUCT* draw = (const DRAWITEMSTRUCT*)lParam;
            UiCanvas canvas;
            if (UiBeginCanvas(&canvas, draw->hDC, &draw->rcItem)) {
                UiFillRect(&canvas, &draw->rcItem, g_settings.palette.card);
                DrawRowText(&canvas, draw->hwndItem, draw->rcItem, 1);
                UiEndCanvas(&canvas);
            }
            return TRUE;
        }

        case WM_NOTIFY:
            if (((const NMHDR*)lParam)->code == NM_CUSTOMDRAW) {
                return HandleSettingsButtonDraw((const NMCUSTOMDRAW*)lParam);
            }
            break;

        case WM_COMMAND:
        {
            HWND hControl = (HWND)lParam;
            SettingsRow* row = FindSettingsRow(hControl);
            if (!row || g_settings.isPopulating) return 0;

            if (row->def.kind != ROW_NUMBER) {
                if (HIWORD(wParam) == BN_CLICKED) UpdateSettingsState();
                return 0;
            }

            switch (HIWORD(wParam)) {
                case EN_CHANGE:
                    UpdateSettingsState();
                    break;
                case EN_SETFOCUS:
                case EN_KILLFOCUS:
                {
                    if (HIWORD(wParam) == EN_KILLFOCUS) {
                        // Show the value that will really be used instead of clamping silently on Apply
                        int value = (int)GetDlgItemInt(hWnd, row->def.controlId, NULL, FALSE);
                        int clamped = ClampInt(value, row->def.minValue, row->def.maxValue);
                        if (clamped != value || GetWindowTextLengthW(hControl) == 0) {
                            SetDlgItemInt(hWnd, row->def.controlId, (UINT)clamped, FALSE);
                        }
                    }
                    RECT field = ScrolledRect(&row->fieldRect);
                    InvalidateRect(hWnd, &field, FALSE);
                    break;
                }
            }
            return 0;
        }

        case WM_LBUTTONDOWN:
        {
            // The edit control is shorter than the field drawn around it; treat the whole field as clickable
            POINT point = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            for (int i = 0; i < g_settings.rowCount; i++) {
                RECT field = ScrolledRect(&g_settings.rows[i].fieldRect);
                if (g_settings.rows[i].def.kind == ROW_NUMBER && PtInRect(&field, point)) {
                    SetFocus(g_settings.rows[i].hControl);
                }
            }
            return 0;
        }

        case WM_VSCROLL:
            // The up-down controls also send WM_VSCROLL, with their window handle in lParam
            if (lParam == 0) HandleSettingsScroll(LOWORD(wParam));
            return 0;

        case WM_MOUSEWHEEL:
        {
            g_settings.wheelDelta += GET_WHEEL_DELTA_WPARAM(wParam) * ScaleDPI(SETTINGS_SCROLL_LINE);
            int pixels = g_settings.wheelDelta / WHEEL_DELTA;
            g_settings.wheelDelta -= pixels * WHEEL_DELTA;
            ScrollSettingsTo(g_settings.scrollPos - pixels);
            return 0;
        }
    }
    return DefWindowProcW(hWnd, message, wParam, lParam);
}

static HFONT CreateSettingsFont(const LOGFONTW* base, int size, LONG weight, const WCHAR* faceName) {
    LOGFONTW font = *base;
    font.lfHeight = size;
    font.lfWeight = weight;
    if (faceName) {
        wcscpy_s(font.lfFaceName, LF_FACESIZE, faceName);
        font.lfCharSet = DEFAULT_CHARSET;
        font.lfQuality = ANTIALIASED_QUALITY;  // ClearType color fringes are obvious on small icons
    }
    return CreateFontIndirectW(&font);
}

static int MeasureFontHeight(HDC hdc, HFONT font) {
    TEXTMETRICW metrics;
    HGDIOBJ oldFont = SelectObject(hdc, font);
    GetTextMetricsW(hdc, &metrics);
    SelectObject(hdc, oldFont);
    return metrics.tmHeight;
}

static void DeleteSettingsFonts(void) {
    HFONT* fonts[] = { &g_settings.hBodyFont, &g_settings.hCaptionFont, &g_settings.hHeadingFont, &g_settings.hGlyphFont };
    for (int i = 0; i < ARRAYSIZE(fonts); i++) {
        if (*fonts[i]) DeleteObject(*fonts[i]);
        *fonts[i] = NULL;
    }
}

static void CreateSettingsFonts(void) {
    DeleteSettingsFonts();

    NONCLIENTMETRICSW metrics = {0};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, g_settingsDpi);
    const LOGFONTW* base = &metrics.lfMessageFont;
    int captionSize = base->lfHeight;                  // 12px at 100%
    int bodySize = MulDiv(captionSize, 14, 12);

    g_settings.hCaptionFont = CreateSettingsFont(base, captionSize, FW_NORMAL, NULL);
    g_settings.hBodyFont = CreateSettingsFont(base, bodySize, FW_NORMAL, NULL);
    g_settings.hHeadingFont = CreateSettingsFont(base, bodySize, FW_SEMIBOLD, NULL);
    g_settings.hGlyphFont = CreateSettingsFont(base, MulDiv(captionSize, 9, 12), FW_BOLD, UI_GLYPH_FONT);

    HDC hdc = GetDC(NULL);
    g_settings.titleHeight = MeasureFontHeight(hdc, g_settings.hBodyFont);
    g_settings.captionHeight = MeasureFontHeight(hdc, g_settings.hCaptionFont);
    ReleaseDC(NULL, hdc);

    for (int i = 0; i < g_settings.rowCount; i++) {
        const SettingsRow* row = &g_settings.rows[i];
        if (row->hHeading) SendMessageW(row->hHeading, WM_SETFONT, (WPARAM)g_settings.hHeadingFont, FALSE);
        if (row->def.kind == ROW_NUMBER) SendMessageW(row->hControl, WM_SETFONT, (WPARAM)g_settings.hBodyFont, FALSE);
    }
}

static HWND CreateSettingsControl(HWND hParent, const WCHAR* className, const WCHAR* text, DWORD style, int controlId) {
    return CreateWindowExW(0, className, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
                           hParent, (HMENU)(INT_PTR)controlId, GetModuleHandleW(NULL), NULL);
}

static void AddSettingsRow(const SettingsRowDef* def) {
    if (g_settings.rowCount >= MAX_SETTINGS_ROWS) return;

    HWND hPanel = g_settings.hPanel;
    SettingsRow* row = &g_settings.rows[g_settings.rowCount++];
    row->def = *def;

    if (def->section) {
        row->hHeading = CreateSettingsControl(hPanel, L"STATIC", def->section, SS_NOPREFIX, 0);
    }

    if (def->kind == ROW_TOGGLE) {
        row->hControl = CreateSettingsControl(hPanel, L"BUTTON", def->text,
                                              WS_TABSTOP | WS_GROUP | BS_AUTOCHECKBOX, def->controlId);
        return;
    }

    // The label must directly precede its control so screen readers associate the two
    row->hLabel = CreateSettingsControl(hPanel, L"STATIC", def->text, SS_OWNERDRAW, 0);

    if (def->kind == ROW_NUMBER) {
        row->hControl = CreateSettingsControl(hPanel, L"EDIT", L"", WS_TABSTOP | WS_GROUP | ES_NUMBER | ES_RIGHT,
                                              def->controlId);
        SendMessageW(row->hControl, EM_SETLIMITTEXT, 5, 0);

        row->hSpinner = CreateSettingsControl(hPanel, UPDOWN_CLASSW, L"",
                                              UDS_SETBUDDYINT | UDS_ARROWKEYS | UDS_NOTHOUSANDS, 0);
        UDACCEL step = { 0, (UINT)def->step };
        SendMessageW(row->hSpinner, UDM_SETBUDDY, (WPARAM)row->hControl, 0);
        SendMessageW(row->hSpinner, UDM_SETRANGE32, (WPARAM)def->minValue, (LPARAM)def->maxValue);
        SendMessageW(row->hSpinner, UDM_SETACCEL, 1, (LPARAM)&step);
        SetWindowSubclass(row->hSpinner, SpinnerSubclassProc, 1, 0);
    } else {
        for (int theme = 0; theme <= UI_THEME_MAX; theme++) {
            row->hOptions[theme] = CreateSettingsControl(hPanel, L"BUTTON", g_themeNames[theme],
                                                         BS_AUTORADIOBUTTON | (theme == 0 ? WS_TABSTOP | WS_GROUP : 0),
                                                         def->controlId + theme);
        }
    }
}

static void CreateSettingsControls(HWND hDialog) {
    g_settings.hPanel = CreateWindowExW(WS_EX_CONTROLPARENT, SETTINGS_PANEL_CLASS, L"",
                                        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_VSCROLL,
                                        0, 0, 0, 0, hDialog, NULL, GetModuleHandleW(NULL), NULL);

    for (int i = 0; i < ARRAYSIZE(g_idleRows); i++) AddSettingsRow(&g_idleRows[i]);

    for (int i = 0; i < g_monitorCount; i++) {
        WCHAR name[ARRAYSIZE(g_monitors[i].friendlyName)];
        MultiByteToWideChar(CP_UTF8, 0, g_monitors[i].friendlyName, -1, name, ARRAYSIZE(name));

        WCHAR text[SETTINGS_TEXT_MAX];
        swprintf_s(text, SETTINGS_TEXT_MAX, L"%s\n%d \xD7 %d%s", name, g_monitors[i].width, g_monitors[i].height,
                   g_monitors[i].isPrimary ? L" \xB7 Primary" : L"");

        SettingsRowDef def = { ROW_TOGGLE, IDC_MONITOR_BASE + i, i == 0 ? L"Monitors" : NULL, text,
                               offsetof(Config, monitorsEnabled) + i * sizeof(int) };
        AddSettingsRow(&def);
    }

    for (int i = 0; i < ARRAYSIZE(g_appRows); i++) AddSettingsRow(&g_appRows[i]);

    g_settings.hConfig = CreateSettingsControl(hDialog, L"BUTTON", L"Show config file", WS_TABSTOP | WS_GROUP, IDC_CONFIG_BTN);
    g_settings.hApply = CreateSettingsControl(hDialog, L"BUTTON", L"Apply", WS_TABSTOP | WS_GROUP, IDC_APPLY_BTN);
    g_settings.hClose = CreateSettingsControl(hDialog, L"BUTTON", L"Close", WS_TABSTOP | WS_GROUP, IDC_CLOSE_BTN);
}

static void PlaceControl(HWND hControl, int x, int y, int width, int height) {
    SetWindowPos(hControl, NULL, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
}

// Positions every row at the current DPI and records the geometry used for painting and scrolling.
static void LayoutSettingsRows(void) {
    int margin = ScaleDPI(SETTINGS_MARGIN);
    int padding = ScaleDPI(SETTINGS_ROW_PADDING);
    int gap = ScaleDPI(SETTINGS_ROW_GAP);
    int hairline = max(1, ScaleDPI(1));
    int left = margin;
    int right = ScaleDPI(SETTINGS_WIDTH) - margin;
    int rowHeight = g_settings.titleHeight + g_settings.captionHeight + ScaleDPI(12);
    int fieldHeight = ScaleDPI(32);
    int y = ScaleDPI(8);

    g_settings.cardCount = 0;
    g_settings.scrollPos = 0;

    for (int i = 0; i < g_settings.rowCount; i++) {
        SettingsRow* row = &g_settings.rows[i];

        if (row->def.section) {
            if (i > 0) y += gap + ScaleDPI(20);
            PlaceControl(row->hHeading, left, y, right - left, g_settings.titleHeight);
            y += g_settings.titleHeight + ScaleDPI(8);

            SetRect(&g_settings.cards[g_settings.cardCount++], left, y, right, y);
            y += gap;
        } else {
            y += 2 * gap + hairline;
        }

        SetRect(&row->rect, left + gap, y, right - gap, y + rowHeight);
        y += rowHeight;
        g_settings.cards[g_settings.cardCount - 1].bottom = y + gap;

        if (row->def.kind == ROW_TOGGLE) {
            PlaceControl(row->hControl, row->rect.left, row->rect.top, row->rect.right - row->rect.left, rowHeight);
            continue;
        }

        int fieldWidth = ScaleDPI(row->def.kind == ROW_NUMBER ? SETTINGS_NUMBER_WIDTH : SETTINGS_THEME_WIDTH);
        RECT* field = &row->fieldRect;
        field->right = row->rect.right - padding;
        field->left = field->right - fieldWidth;
        field->top = row->rect.top + (rowHeight - fieldHeight) / 2;
        field->bottom = field->top + fieldHeight;

        int labelLeft = row->rect.left + padding;
        PlaceControl(row->hLabel, labelLeft, row->rect.top, field->left - padding - labelLeft, rowHeight);

        int inset = ScaleDPI(3);
        if (row->def.kind == ROW_NUMBER) {
            int spinnerWidth = ScaleDPI(22);
            PlaceControl(row->hControl, field->left + ScaleDPI(8), field->top + (fieldHeight - g_settings.titleHeight) / 2,
                         ScaleDPI(SETTINGS_EDIT_WIDTH), g_settings.titleHeight);
            PlaceControl(row->hSpinner, field->right - inset - spinnerWidth, field->top + inset,
                         spinnerWidth, fieldHeight - 2 * inset);
        } else {
            int optionCount = UI_THEME_MAX + 1;
            int available = fieldWidth - 2 * inset;
            for (int option = 0; option < optionCount; option++) {
                int start = available * option / optionCount;
                int end = available * (option + 1) / optionCount;
                PlaceControl(row->hOptions[option], field->left + inset + start, field->top + inset,
                             end - start, fieldHeight - 2 * inset);
            }
        }
    }

    g_settings.contentHeight = y + gap + margin;
}

// Sizes the window to its content, scrolling the rows when they do not fit on the monitor.
static void LayoutSettingsWindow(HWND hDialog, HMONITOR hMonitor, const POINT* position) {
    MONITORINFO monitor = {0};
    monitor.cbSize = sizeof(monitor);
    GetMonitorInfoW(hMonitor, &monitor);
    int workWidth = monitor.rcWork.right - monitor.rcWork.left;
    int workHeight = monitor.rcWork.bottom - monitor.rcWork.top;

    LayoutSettingsRows();

    RECT frame = {0};
    AdjustWindowRectExForDpi(&frame, (DWORD)GetWindowLongW(hDialog, GWL_STYLE), FALSE,
                             (DWORD)GetWindowLongW(hDialog, GWL_EXSTYLE), g_settingsDpi);
    int frameWidth = frame.right - frame.left;
    int frameHeight = frame.bottom - frame.top;

    int footerHeight = ScaleDPI(SETTINGS_FOOTER_HEIGHT);
    int maxPanelHeight = workHeight - frameHeight - footerHeight - 2 * ScaleDPI(8);
    int panelHeight = min(g_settings.contentHeight, max(maxPanelHeight, ScaleDPI(120)));
    int width = ScaleDPI(SETTINGS_WIDTH);
    if (panelHeight < g_settings.contentHeight) {
        width += GetSystemMetricsForDpi(SM_CXVSCROLL, g_settingsDpi);
    }

    int windowWidth = width + frameWidth;
    int windowHeight = panelHeight + footerHeight + frameHeight;
    int x = position ? position->x : monitor.rcWork.left + (workWidth - windowWidth) / 2;
    int y = position ? position->y : monitor.rcWork.top + (workHeight - windowHeight) / 2;
    SetWindowPos(hDialog, NULL, x, y, windowWidth, windowHeight, SWP_NOZORDER | SWP_NOACTIVATE);

    PlaceControl(g_settings.hPanel, 0, 0, width, panelHeight);
    SCROLLINFO info = {0};
    info.cbSize = sizeof(info);
    info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMax = g_settings.contentHeight - 1;
    info.nPage = (UINT)panelHeight;
    SetScrollInfo(g_settings.hPanel, SB_VERT, &info, TRUE);

    int margin = ScaleDPI(SETTINGS_MARGIN);
    int buttonWidth = ScaleDPI(96);
    int buttonHeight = ScaleDPI(32);
    int buttonY = panelHeight + (footerHeight - buttonHeight) / 2;
    int closeX = width - margin - buttonWidth;
    PlaceControl(g_settings.hConfig, margin, buttonY, ScaleDPI(132), buttonHeight);
    PlaceControl(g_settings.hApply, closeX - ScaleDPI(8) - buttonWidth, buttonY, buttonWidth, buttonHeight);
    PlaceControl(g_settings.hClose, closeX, buttonY, buttonWidth, buttonHeight);
}

static void DeleteSettingsBrushes(void) {
    if (g_settings.hWindowBrush) DeleteObject(g_settings.hWindowBrush);
    if (g_settings.hFieldBrush) DeleteObject(g_settings.hFieldBrush);
    g_settings.hWindowBrush = NULL;
    g_settings.hFieldBrush = NULL;
}

static void RefreshSettingsTheme(HWND hDialog) {
    int theme = g_app.config.uiTheme;
    UiLoadPalette(theme, &g_settings.palette);

    DeleteSettingsBrushes();
    g_settings.hWindowBrush = CreateSolidBrush(g_settings.palette.window);
    g_settings.hFieldBrush = CreateSolidBrush(g_settings.palette.field);

    UiApplyTitleBarTheme(hDialog, theme, &g_settings.palette);
    SetWindowTheme(g_settings.hPanel, UiIsDarkTheme(theme) ? L"DarkMode_Explorer" : NULL, NULL);  // Scroll bar
    RedrawWindow(hDialog, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

static void PaintSettingsFooter(HWND hDialog) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hDialog, &ps);
    RECT panel;
    RECT rect;
    GetClientRect(g_settings.hPanel, &panel);
    GetClientRect(hDialog, &rect);
    FillRect(hdc, &rect, g_settings.hWindowBrush);

    rect.top = panel.bottom;
    rect.bottom = rect.top + max(1, ScaleDPI(1));
    SetDCBrushColor(hdc, g_settings.palette.divider);
    FillRect(hdc, &rect, (HBRUSH)GetStockObject(DC_BRUSH));
    EndPaint(hDialog, &ps);
}

static LRESULT CALLBACK SettingsDialogProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            PaintSettingsFooter(hWnd);
            return 0;

        case WM_CTLCOLORBTN:
            return (LRESULT)g_settings.hWindowBrush;

        case WM_NOTIFY:
            if (((const NMHDR*)lParam)->code == NM_CUSTOMDRAW) {
                return HandleSettingsButtonDraw((const NMCUSTOMDRAW*)lParam);
            }
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case IDOK:  // Enter
                case IDC_APPLY_BTN:
                    if (IsWindowEnabled(g_settings.hApply)) ApplySettings(hWnd);
                    break;
                case IDC_CONFIG_BTN:
                    LogMessage("Settings: Opening config file location");
                    OpenConfigFileLocation();
                    break;
                case IDCANCEL:  // Escape
                case IDC_CLOSE_BTN:
                    LogMessage("Settings: Dialog closed");
                    DestroyWindow(hWnd);
                    break;
            }
            return 0;

        case WM_MOUSEWHEEL:
            return SendMessageW(g_settings.hPanel, message, wParam, lParam);

        // DefWindowProc does not restore focus to a child control when the window is reactivated
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) {
                HWND hFocus = GetFocus();
                if (hFocus && IsChild(hWnd, hFocus)) g_settings.hLastFocus = hFocus;
                return 0;
            }
            break;
        case WM_SETFOCUS:
            if (g_settings.hLastFocus) SetFocus(g_settings.hLastFocus);
            return 0;

        case WM_DPICHANGED:
        {
            const RECT* suggested = (const RECT*)lParam;
            POINT position = { suggested->left, suggested->top };
            g_settingsDpi = HIWORD(wParam);
            CreateSettingsFonts();
            LayoutSettingsWindow(hWnd, MonitorFromRect(suggested, MONITOR_DEFAULTTONEAREST), &position);
            RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            return 0;
        }

        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            RefreshSettingsTheme(hWnd);  // Picks up contrast theme changes
            break;

        case WM_DESTROY:
            g_hSettingsDialog = NULL;
            return 0;

        case WM_NCDESTROY:
            // Children are gone by now, so nothing still uses these resources
            DeleteSettingsFonts();
            DeleteSettingsBrushes();
            BufferedPaintUnInit();
            break;
    }
    return DefWindowProcW(hWnd, message, wParam, lParam);
}

static void RegisterSettingsClasses(void) {
    static int registered = 0;
    if (registered) return;
    registered = 1;

    WNDCLASSW wc = {0};
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);

    wc.lpfnWndProc = SettingsDialogProc;
    wc.hIcon = g_hIconActive;
    wc.lpszClassName = SETTINGS_DIALOG_CLASS;
    RegisterClassW(&wc);

    wc.lpfnWndProc = SettingsPanelProc;
    wc.hIcon = NULL;
    wc.lpszClassName = SETTINGS_PANEL_CLASS;
    RegisterClassW(&wc);

    INITCOMMONCONTROLSEX controls = { sizeof(controls), ICC_STANDARD_CLASSES | ICC_UPDOWN_CLASS };
    InitCommonControlsEx(&controls);
}

void ShowSettingsDialog() {
    EnsureCursorVisible("settings dialog opened");

    if (g_hSettingsDialog) {
        SetForegroundWindow(g_hSettingsDialog);
        return;
    }

    // Only this window is per-monitor DPI aware. The rest of the app stays system DPI aware so monitor
    // and screen saver coordinates keep their existing meaning.
    DPI_AWARENESS_CONTEXT oldContext = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    RegisterSettingsClasses();
    memset(&g_settings, 0, sizeof(g_settings));
    BufferedPaintInit();

    // Open on the monitor the user is working on. Creating the window there gives it that monitor's DPI.
    POINT cursor;
    GetCursorPos(&cursor);
    HMONITOR hMonitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitor = {0};
    monitor.cbSize = sizeof(monitor);
    GetMonitorInfoW(hMonitor, &monitor);

    HWND hDialog = CreateWindowExW(WS_EX_CONTROLPARENT, SETTINGS_DIALOG_CLASS, L"OLED Aegis Settings",
                                   WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
                                   monitor.rcWork.left, monitor.rcWork.top, 0, 0,
                                   NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (hDialog) {
        g_hSettingsDialog = hDialog;
        g_settingsDpi = GetDpiForWindow(hDialog);

        CreateSettingsControls(hDialog);
        CreateSettingsFonts();
        RefreshSettingsTheme(hDialog);
        LayoutSettingsWindow(hDialog, hMonitor, NULL);
        WriteSettingsControls();

        g_settings.hLastFocus = g_settings.rows[0].hControl;
        ShowWindow(hDialog, SW_SHOW);
        SetForegroundWindow(hDialog);
    } else {
        LogMessage("Failed to create settings window: %lu", GetLastError());
        BufferedPaintUnInit();
    }

    if (oldContext) SetThreadDpiAwarenessContext(oldContext);
}

// Gives the settings window standard dialog keyboard handling (Tab, arrows, Enter, Escape).
int ProcessSettingsMessage(MSG* msg) {
    if (!g_hSettingsDialog || !IsDialogMessageW(g_hSettingsDialog, msg)) return 0;

    if (g_hSettingsDialog && msg->message == WM_KEYDOWN) ScrollFocusedSettingIntoView();
    return 1;
}

void ApplySettings(HWND hWnd) {
    Config old = g_app.config;
    ReadSettingsControls(&g_app.config);

    for (int i = 0; i < g_monitorCount; i++) {
        int wasEnabled = old.monitorsEnabled[i];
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

    if (!old.perMonitorInputDetection && g_app.config.perMonitorInputDetection) {
        time_t now = time(NULL);
        for (int i = 0; i < g_monitorCount; i++) {
            g_monitorStates[i].lastInputTime = now;
        }
        LogMessage("Per-monitor mode enabled: reset all monitor idle times");
    }

    SaveConfig();
    UpdateStartupRegistry();

    LogMessage("Settings applied: timeout %ds->%ds, interval %dms->%dms, media %d->%d, twitchMediaBypass %d->%d, debug %d->%d, startup %d->%d, perMonitor %d->%d, turnOffDisplays %d->%d, pixelShift %dpx, uiTheme %s->%s",
             old.idleTimeout, g_app.config.idleTimeout,
             old.checkInterval, g_app.config.checkInterval,
             old.mediaDetectionEnabled, g_app.config.mediaDetectionEnabled,
             old.allowScreenSaverDuringTwitchMedia, g_app.config.allowScreenSaverDuringTwitchMedia,
             old.debugMode, g_app.config.debugMode,
             old.startupEnabled, g_app.config.startupEnabled,
             old.perMonitorInputDetection, g_app.config.perMonitorInputDetection,
             old.turnOffDisplaysWhenIdle, g_app.config.turnOffDisplaysWhenIdle,
             g_app.config.pixelShiftCompensation,
             GetUiThemeName(old.uiTheme), GetUiThemeName(g_app.config.uiTheme));

    if (old.uiTheme != g_app.config.uiTheme) {
        UiApplyMenuTheme(g_app.config.uiTheme);
        RefreshSettingsTheme(hWnd);
    }

    if (old.checkInterval != g_app.config.checkInterval) {
        KillTimer(g_app.hWnd, TIMER_IDLE_CHECK);
        SetTimer(g_app.hWnd, TIMER_IDLE_CHECK, g_app.config.checkInterval, NULL);
        LogMessage("Timer recreated with new interval: %dms", g_app.config.checkInterval);
    }

    WriteSettingsControls();
}

static void AppendTrayMenuItem(HMENU hMenu, UINT commandId, const WCHAR* text, HBITMAP hIcon) {
    MENUITEMINFOW item = {0};
    item.cbSize = sizeof(item);
    item.fMask = MIIM_ID | MIIM_STRING | (hIcon ? MIIM_BITMAP : 0);
    item.wID = commandId;
    item.dwTypeData = (LPWSTR)text;
    item.hbmpItem = hIcon;
    InsertMenuItemW(hMenu, GetMenuItemCount(hMenu), TRUE, &item);
}

void ShowTrayMenu(HWND hWnd) {
    POINT pt;
    GetCursorPos(&pt);
    g_app.trayMenuActive = 1;
    EnsureCursorVisible("tray menu opened");

    UiApplyMenuTheme(g_app.config.uiTheme);

    // Contrast themes recolor menu text on selection, which a fixed-color icon cannot follow
    HBITMAP icons[3] = {0};
    if (!UiIsHighContrast()) {
        const WCHAR glyphs[3] = { UI_GLYPH_POWER, UI_GLYPH_SETTINGS, UI_GLYPH_CLOSE };
        UiPalette palette;
        UiLoadPalette(g_app.config.uiTheme, &palette);
        for (int i = 0; i < ARRAYSIZE(icons); i++) {
            icons[i] = UiCreateGlyphBitmap(glyphs[i], GetSystemMetrics(SM_CXSMICON), palette.text);
        }
    }

    HMENU hMenu = CreatePopupMenu();
    AppendTrayMenuItem(hMenu, IDM_DISPLAY_OFF, L"&Turn off displays", icons[0]);
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendTrayMenuItem(hMenu, IDM_SETTINGS, L"&Settings", icons[1]);
    AppendTrayMenuItem(hMenu, IDM_EXIT, L"E&xit", icons[2]);

    // The owner must be in the foreground, and receive a message afterwards, for the menu to
    // close when the user clicks elsewhere (see the TrackPopupMenu documentation)
    SetForegroundWindow(hWnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hWnd, NULL);
    PostMessageW(hWnd, WM_NULL, 0, 0);

    DestroyMenu(hMenu);
    for (int i = 0; i < ARRAYSIZE(icons); i++) {
        if (icons[i]) DeleteObject(icons[i]);
    }

    g_app.trayMenuActive = 0;
    EnsureCursorVisible("tray menu closed");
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
            g_app.config.turnOffDisplaysWhenIdle = 0;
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

                // In this mode idle never starts the screen saver. The code below still runs to
                // dismiss one that was started manually.
                if (g_app.config.turnOffDisplaysWhenIdle && TurnOffDisplaysIfIdle()) {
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
                            if (!g_monitorStates[i].screenSaverActive && !g_app.config.turnOffDisplaysWhenIdle) {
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
                            } else if (!g_monitorStates[i].screenSaverActive && !g_app.config.turnOffDisplaysWhenIdle) {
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
                    int displaysOff = (displayState == PowerMonitorOff);
                    if (g_app.displaysOff && !displaysOff) g_app.displayIdleStart = GetTickCount();
                    g_app.displaysOff = displaysOff;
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
                ShowSettingsDialog();
            }

            LogMessage("Monitor configuration updated: %d -> %d monitors", oldMonitorCount, g_monitorCount);
            break;

        case WM_TRAYICON:
            if (lParam == WM_RBUTTONUP) {
                LogMessage("User: Right-clicked tray icon - opening context menu");
                ShowTrayMenu(hWnd);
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
                    LogMessage("User: Selected 'Turn off displays' from tray menu");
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
            }

            if (g_logFile) {
                fclose(g_logFile);
                g_logFile = NULL;
            }

            if (g_blackBrush) {
                DeleteObject(g_blackBrush);
                g_blackBrush = NULL;
            }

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
        if (ProcessSettingsMessage(&msg)) continue;
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    return (int)msg.wParam;
}
