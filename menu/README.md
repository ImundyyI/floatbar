# FloatMenu

A KDE Plasma-style start menu for Windows 11 that shares its theme and settings file with FloatBar.

It is one C++ file using plain Win32, Direct2D and DirectWrite, the same as the bar. That avoids a browser engine
or .NET runtime in memory, and lets it sleep completely while closed.

## Try it

1. Put `FloatMenu.exe` in the same folder as `FloatBar.exe`. The bar starts it and its start button opens it.
   To try it alone, just run `FloatMenu.exe`.
2. Press the **Windows key** or **Alt+F1** to open or close it. Shortcuts such as Win+E still work as usual.

With several monitors, a start button opens the menu on its own screen, and the keys open it on the screen the mouse is on.

The exe is unsigned, so Windows SmartScreen may warn about it. Building it yourself avoids that.

| Key | Action |
|---|---|
| Type | Search apps (`vsc` finds Visual Studio Code) |
| Enter / Ctrl+Shift+Enter | Open / open as administrator |
| Arrows, Page Up/Down | Move |
| Tab | Favourites, Frequent, All apps |
| Ctrl+P or right-click | Add to or remove from favourites |
| Esc | Clear the search, then close |

The search box takes the usual Windows text keys: Ctrl+A, C, X, V, Z and Y, Shift with the arrows, Home or End to select,
and Ctrl with the arrows, Backspace or Delete to work by word. You can also drag, double-click or triple-click to select.
While it is empty, the arrow keys move through the apps.

Right-click an app for **Pin to taskbar** or **Unpin from taskbar**. This needs FloatBar to be running.

If nothing matches, Enter runs what you typed as a command.

## Customise

Click the gear, or edit `%APPDATA%\FloatBar\settings.ini`. Saving applies it at once. `[theme]` changes the bar and the
menu together; `[menu]` is only this menu. `settings.sample.ini` lists every key. Without the bar, copy it there yourself.

If JetBrainsMono Nerd Font is missing, the next font in the list is used, and icons come from the icon fonts built
into Windows. Favourites and launch counts are kept in `%LOCALAPPDATA%\FloatBar\menu-state.tsv`.

## Getting the normal Windows start menu back

It is never removed or changed. While FloatMenu runs, it only catches a lone tap of the Windows key.

- To give the key back but keep this menu, set `replace_windows_key = false` in the settings file.
- Running `FloatMenu.exe --quit`, ending it in Task Manager, or a crash also gives the key back at once.
- The first version's `windows_key` setting is no longer used, so an old settings file needs no change.
- To remove it, quit it and delete `FloatMenu.exe`. FloatMenu adds nothing to startup or the registry.

## Build

- **Visual Studio 2022** with "Desktop development with C++": open "x64 Native Tools Command Prompt" and run `build-msvc.bat`.
- **MinGW-w64** (Linux or MSYS2): `sh build-mingw.sh`.

## Measure CPU and RAM

With FloatBar and FloatMenu running, right-click the bar and choose **Measure CPU and RAM**.

Run it once with the menu closed, and once while opening it and searching.
CPU is the share of the whole PC, as Task Manager shows it. On 16 GB of RAM, 1% is about 164 MB.
**The under-1% target has not been measured on Windows yet.**

## What was tested

Tested under Wine 9 on Linux, not on Windows:

- opening and closing by message (as the bar will) and by hotkey, and the open/closed message back to the bar
- the Windows key opening and closing the menu, Win+E being left alone, and turning the key off again
- two monitors, one with negative coordinates: clicks and the Windows key on each, and a bar at the top of a screen
- search box keys, mouse selection, clipboard and undo
- pinning messages, with a stand-in for the bar
- search, launching an app, right-click menu, live settings reload, background image, the second-click power check, `--quit`
- no CPU time used in 15 seconds open and idle, nor in 15 seconds closed

Not tested, because it needs Windows 11:

- the real app list and icons, including Store apps (Wine has no such list, so the shortcut fallback was used)
- that the Windows menu itself stays shut when the Windows key is tapped (Wine has no such menu)
- lock, sleep, sign out, restart, shut down, run as administrator
- screens with scaling above 100%, monitors with different scaling, the built-in icon font fallback
- the MSVC build, and running together with the real FloatBar

Known limits: no blur behind the menu; screen readers cannot read it; the
Windows key opens the Windows menu while an administrator window has focus.
