# OLED Aegis

A Windows screen saver app tailored for OLED monitors.

Current version: `1.3.1`

## What's Different In This Fork

This fork is maintained by [Mxlted](https://github.com/Mxlted). It focuses on multi-monitor OLED setups where each display may need different screen saver behavior depending on where input and media playback are actually happening.

Reasons you may want this version:

* **Per-monitor media awareness**: If YouTube or other media is playing on one monitor, only that monitor is protected from the screen saver. Other idle enabled monitors can still blank normally.
* **Twitch Drops mode**: Optionally allow the screen saver during Twitch browser playback, so Drops can keep progressing while the display is protected.
* **Better browser video handling**: Non-fullscreen browser video windows are detected and mapped to the monitor they are actually visible on.
* **Reduced monitor bleed-through detection**: Maximized browser windows with invisible Windows resize borders should not accidentally count as media playing on the neighboring monitor.
* **Per-monitor input detection**: Unused monitors can activate independently while you keep working on another monitor.
* **Tray cursor fixes**: The mouse cursor is restored when using the tray icon, settings window, or context menu.
* **Lightweight polling optimizations**: Media detection, tray icon updates, and topmost refreshes are throttled/cached so the app stays low overhead.

## Why This Exists

Windows 11's built-in screen saver can be awkward for OLED monitor setups:

* Randomly not activating after putting the computer to sleep.
* Breaks Bluetooth pause/play interactions when the screen saver is active.
* **Does not provide a way to only turn on screen saver on one monitor in a
  multi-monitor setup.**

OLED Aegis solves these problems by implementing a screen saver app in the
simplest way possible: draw a black fullscreen window after a period of user
inactivity on the specified monitors.

> **Note**: It should work just fine on Windows 10 (version 1607 or later), but Windows 11 is the primary tested target.

## Download & Installation

Download the latest `oled_aegis.exe` from the [Releases page](https://github.com/Mxlted/oled_aegis/releases). No installation required - simply run the executable.

For convenient access, you can place it in any folder and create a shortcut, or add it to your Windows startup folder.

## Features

* **Per-Monitor Control**: Enable screen saver on specific monitors only
* **Per-Monitor Input Detection**: Optionally track input separately for each monitor, allowing unused monitors to activate screen saver while you continue using others
* **Per-Monitor Media Awareness**: Doesn't activate the screen saver on a monitor where media is playing
* **Reliable Activation**: Consistently activates after system sleep/wake cycles
* **Minimal Resource Usage**: Written in pure C with no external dependencies
* **Simple Configuration**: Edit a plain text INI file or use the system tray menu
* **System Tray Integration**: Taskbar icon for easy control
* **Turn off displays**: Power off the displays from the tray menu, so OLED panels can run their standby maintenance instead of showing a black image. Optionally do this on idle too, in place of the black screen saver
* **Startup Support**: Automatically run when Windows starts
* **Themes**: Light, dark, and pure-black OLED themes for the settings window. The tray menu follows along (light or dark)
* **Accessible Settings**: Full keyboard navigation, screen reader names, Windows contrast themes, and sharp text at any display scale

## Configuration

![Right-click tray icon to configure the app settings.](images/settings_window_example.png)

Configuration is stored in `%APPDATA%\OLED_Aegis\oled_aegis.ini`. This file is created automatically on first run.

### Settings

* **idleTimeout**: Seconds of inactivity before screen saver activates (default: 300 seconds = 5 minutes)
* **checkInterval**: Milliseconds between idle time checks (default: 1000ms, min: 250ms, max: 10000ms)
* **pixelShiftCompensation**: Pixels to expand the screen saver window beyond the monitor's reported bounds on each side (default: 0, disabled). Set to `4`–`8` if your QD-OLED panel's hardware pixel shift feature causes a thin strip of the desktop to appear at the screen edge during screen saver activation.
* **mediaDetectionEnabled**: Set to `1` to prevent screen saver on monitors with visible media playback, `0` to disable (default: 1)
* **allowScreenSaverDuringTwitchMedia**: Set to `1` to allow the screen saver over Twitch browser playback, useful for Twitch Drops when you are away (default: 0)
* **startupEnabled**: Set to `1` to run at Windows startup, `0` to disable (default: 0)
* **debugMode**: Set to `1` to enable debug logging to `%APPDATA%\OLED_Aegis\oled_aegis_debug.log`, `0` to disable (default: 0). **Note:** only for troubleshooting issues.
* **perMonitorInputDetection**: Set to `1` to track input separately for each monitor (default: 0). When enabled, each monitor has its own idle timer based on mouse cursor position and focused window location. This allows the screen saver to activate on unused monitors while you continue working on others.
* **turnOffDisplaysWhenIdle**: Set to `1` to power off the displays after `idleTimeout`, like the Windows "Turn off display" setting, instead of showing the black screen saver (default: 0). See [Turn Off Displays Mode](#turn-off-displays-mode-turnoffdisplayswhenidle1).
* **uiTheme**: Theme for the settings window and tray menu. `0` = Light, `1` = Dark, `2` = OLED pure black (default: 0)
* **monitorEnabled_\<device\>**: Set to `1` to enable screen saver on the specified monitor, `0` to disable (default: 1 for all).

## Usage

### System Tray

* **Right-click** the tray icon to access:
  * Turn off displays (powers off all displays after about a second, like the Windows "Turn off display" power setting; any keyboard or mouse input wakes them)
  * Settings
  * Exit

* **Left-click** to toggle screen saver manually

### Behavior

#### Global Mode (default)
The screen saver will automatically activate on enabled monitors without visible media playback when:
1. No user input (keyboard/mouse) for `idleTimeout` seconds
2. No media is playing on that monitor (if `mediaDetectionEnabled=1`)

If `allowScreenSaverDuringTwitchMedia=1`, Twitch browser playback is ignored by media detection so the screen saver can still activate while Twitch Drops continue playing.

The screen saver will automatically deactivate from monitors when:
1. Any user input is detected
2. Media starts playing on that monitor (if `mediaDetectionEnabled=1`)

#### Per-Monitor Mode (`perMonitorInputDetection=1`)
Each enabled monitor has its own independent idle timer. Input is attributed to monitors based on:
- **Mouse movement**: Updates the idle timer for the monitor where the cursor is located
- **Keyboard input**: Updates the idle timer for the monitor containing the focused window, and also the monitor where the cursor is located

This allows you to:
- Continue using one monitor while others activate their screen savers
- Have different monitors timeout independently based on where you're actively working
- Keep your OLED monitor protected while watching content on a secondary display

#### Turn Off Displays Mode (`turnOffDisplaysWhenIdle=1`)
After `idleTimeout` seconds without input, all displays are powered off instead of being covered by a black window. Any keyboard or mouse input wakes them.

- Windows can only power off all displays together, so this ignores the per-monitor settings, and media playing on any monitor keeps all of them on (if `mediaDetectionEnabled=1`).
- The countdown starts over after media stops, or if something other than input wakes the displays.
- Left-clicking the tray icon still shows the black screen saver on the enabled monitors.
- On PCs that use Modern Standby (mostly laptops), turning off the displays may also put the PC to sleep.

## Building

Requires Visual Studio (2015 or later) with the C++ build tools installed.

### Windows (Command Prompt)
```batch
build.bat
```

### Windows (PowerShell)
```powershell
.\build.ps1
```

### WSL
```bash
./build.sh
```

### Manual Build
```batch
rc.exe /fo oled_aegis.res src\oled_aegis.rc
cl.exe src\oled_aegis.c src\ui.c /Fe:oled_aegis.exe /O2 /MD /D "INITGUID" /link /MANIFEST:NO oled_aegis.res user32.lib shell32.lib ole32.lib uuid.lib gdi32.lib advapi32.lib comctl32.lib powrprof.lib psapi.lib dwmapi.lib
```

See [BUILD.md](BUILD.md) for more information.

## Why didn't you just make a custom Screen Saver (`.scr`)?

From my testing, it is not possible to have a real Windows screensaver (`.scr`
launched by the OS) affect only one monitor while leaving the others showing
their normal desktop / video playback.

Even if a `.scr` program specifically draws on only one monitor, when Windows
activates a screensaver due to timeout, Explorer switches into a screensaver
mode and the desktop window manager creates an internal blank backdrop surface
which is applied to *all* monitors.

Also, one of the primary issues I had with the built-in screen saver was it's
apparent disabling of Bluetooth media controls, so using the built-in screen
saver wouldn't resolve this particular issue.

