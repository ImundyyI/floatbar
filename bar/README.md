# FloatBar

A floating, KDE Plasma-style taskbar for Windows 11. Version 0.8, developed under Wine and only partly tested on Windows 11 (see "What was tested").

## Try it
1. Unzip to a folder you will keep, such as `C:\Tools\FloatBar`.
2. Run `FloatBar.exe`. It is unsigned, so SmartScreen may warn you. You can build it yourself instead (below).
3. Right-click an empty part of the bar for: settings, start button GIF, background picture, start at sign-in, quit.

There is no installer. Running it creates `%APPDATA%\FloatBar\settings.ini`, hides the Windows taskbar, and turns on
Windows' own "auto-hide taskbar" setting so the space is freed. Both are put back when it closes.

`FloatMenu.exe` in the same folder is the start menu. Without it, the start button opens the normal Windows one.

## Make it yours
Everything is in one file, `settings.ini`: right-click the bar, then **Edit settings**. Saving applies it at once.

- **Start button**: right-click, then "Choose start button picture or GIF". The file is copied to the
  settings folder, replacing the one chosen before, so only one is kept for the button and one for the background.
  With a Nerd Font installed, `glyph = F303` in `[start]` shows a symbol instead (Arch in this case).
- **Background**: right-click, then "Choose background picture". `image_dim` controls how readable the text stays.
- **Pinned apps**: right-click an app on the bar, or in the start menu, and choose "Pin to taskbar" or "Unpin from taskbar".
  They sit beside the start button, and other running apps come after the thin line.
- **Reorder**: drag apps along the bar. Pinned apps move among pinned apps, and the others among themselves. The pinned
  order is saved and is the same on every monitor. The order of other apps lasts until FloatBar closes.
- **Dock look**: `width = fit`. **Top panel**: `position = top`. **Centred running apps**: `align = center`.
- **Monitors**: there is a bar on every monitor, and bars come and go as monitors do. `monitors = main` keeps just one.
  `show_windows = monitor` makes each bar list only the windows on its own monitor.
- **Sections and looks**, under `[style]`: `pills = false` joins the sections into one bar. `hover_effect` is `dock`,
  `lift`, `grow` or `none`. `accent_glow` is the light under the app you are using.
- **Live parts**: right-click the bar, then **Show**, to switch any of them on or off.
  - CPU, RAM and GPU rings turn amber at 60% and red at 85%. Click one for Task Manager.
  - The network graph shows download and upload. Click it for network settings.
  - Now playing appears while a player is open. Click the title to go to the player.
  - The visualiser follows the sound going to your speakers. Nothing is recorded. It rests while nothing plays.
  - Weather needs a city: right-click, then **Weather city**.
- When there is little room, the extra parts step aside one by one so that your apps keep theirs.
- Two samples are in `examples`.

When a new version brings a new section of settings, it is added to the end of your file. Nothing already in the file is
changed. A new line inside an older section is not added for you: `default_settings.cpp` lists them all.

## What goes over the internet
Only the weather, and only if you set a city. The city's name goes to [Open-Meteo](https://open-meteo.com) to find where it
is, then its position every half hour. Weather data by Open-Meteo.com, under
[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). `show = false` under `[weather]` stops it.

## Get the Windows taskbar back
| Situation | What to do |
|---|---|
| Normal | Right-click the bar, then "Quit and restore the Windows taskbar" |
| The bar crashed | Nothing. A second small FloatBar process notices and restores it |
| The bar is frozen | Press **Ctrl+Alt+Shift+B** |
| Anything else | Run `Restore Windows taskbar.bat` |
| Last resort | Task Manager (Ctrl+Shift+Esc), right-click Windows Explorer, Restart. If the taskbar still hides itself, turn off Settings > Personalisation > Taskbar > Taskbar behaviours > Automatically hide |

**Stop it starting at sign-in**: untick "Start at sign-in" in the right-click menu, or switch it off in
Settings > Apps > Startup. It is off until you turn it on.
**Remove it**: quit, untick sign-in, delete the folder and `%APPDATA%\FloatBar`.
Version 0.1 and 0.2 could leave the folder "in use" by apps opened from the bar. Close those apps, or restart the PC, to delete it.

## Measure CPU and RAM
The goal is under 1% of both. Version 0.8 measured 0.12% CPU and 0.46% RAM (about 150 MB of 32 GB) on one Windows 11 PC,
FloatMenu included. To measure yours, right-click the bar and choose
**Measure CPU and RAM**, or run `Measure CPU and RAM.bat`. It takes a minute. It is built into FloatBar.exe, so
PowerShell's rules about unsigned scripts do not apply.

The visualiser costs the most, so also try it with music playing, with **Show > Sound visualiser** on and off.
Do it once with the built-in icon and once with your GIF. If the GIF costs too much, lower `gif_max_fps`
or set `gif_play = hover`. It does not count the extra work Windows' own compositor (`dwm.exe`) does to show the GIF.

## Why it should be light
- C++ on plain Win32, one small .exe. No browser engine, .NET or background service.
- Windows tells it when windows, focus, battery, music or settings change. The clock wakes it once a minute, and the
  usage meters every two seconds. Everything stops while the screen is off or locked, and behind full-screen apps.
- A GIF is decoded once at button size and capped at 15 frames a second. After its first loop each frame is a memory
  copy. It stops while the screen is off or locked, in battery saver, and behind full-screen apps.

## Build
- Visual Studio: open "x64 Native Tools Command Prompt for VS" and run `build-msvc.bat`.
- MinGW-w64, on Linux or MSYS2: `sh build.sh` (in MSYS2: `PREFIX= sh build.sh`).

The included .exe was built with MinGW-w64. The Visual Studio script has not been run.

## What was tested
On a Windows 11 PC: the hidden tray icons popup, and CPU and RAM use.

Under Wine on Linux: drawing and transparency, 100% and 150% scaling, GIF playback, background picture, live settings,
pinning and unpinning from the bar and from FloatMenu, dragging to reorder, hover labels, switching and minimising windows, hiding for a full-screen window, opening and closing FloatMenu, the
sign-in switch, the CPU and RAM check, bars on three simulated monitors, and restoring the taskbar after quit, a killed process and Ctrl+Alt+Shift+B.
The sections, hover effects, glow, usage rings, network graph, music controls, visualiser and weather were tested there too, with
made-up usage, music, sound and weather in place of the real ones.

Only Windows 11 can confirm:
- the real Windows taskbar stays hidden, and its space is freed and given back
- CPU use with the visualiser running
- plugging monitors in and out, and monitors with different scaling
- pinning Store apps, and matching pinned apps such as Discord to their windows after an update
- Store app icons, virtual desktops, flashing windows, battery, lock and screen-off pauses
- real GPU and network readings, real players and sound, and real answers from Open-Meteo
- the quick settings and calendar buttons, the picture chooser, and dark right-click menus
- how it behaves at sign-in and after Explorer restarts

## Known limits
- Tray icons are not on the bar. The small arrow opens Windows' own popup of hidden icons. It cannot show icons that you
  set to always appear on the Windows taskbar. Turn those off in Settings > Personalisation > Taskbar > Other system tray
  icons to have them in the popup. If Windows refuses to open the popup, the arrow shows the whole Windows taskbar instead.
  What happened at the last click is then in `%TEMP%\FloatBar-tray.txt`.
- See-through, but no blur behind the bar.
- Windows running as administrator can be shown, but may not minimise from the bar.
- One icon per window; no grouping or thumbnails.
