# floatbar

A floating, KDE Plasma-style taskbar and start menu for Windows 11. Plain C++ and Win32, with one settings file for both.

![The bar, drawn under Wine](bar/preview.png)

## Try it
Download [FloatBar.zip](download/FloatBar.zip), unzip it to a folder you will keep, and run `FloatBar.exe`.
Right-click the bar for settings, pictures, start at sign-in, and quitting. If anything goes wrong,
**Ctrl+Alt+Shift+B** or `Restore Windows taskbar.bat` brings the Windows taskbar back.

The programs are unsigned, so SmartScreen may warn you. You can build them yourself instead.

## What is here
| Folder | Contents |
|---|---|
| [bar](bar) | FloatBar, the taskbar: customising, restoring the Windows taskbar, building, limits |
| [menu](menu) | FloatMenu, the start menu: keys, customising, building, limits |
| [CONTRACT.md](CONTRACT.md) | How the two programs share settings and talk to each other |

## Status
Early. Tested under Wine on Linux. The goal is under 1% CPU and RAM, and that has not been confirmed on Windows 11 yet.
