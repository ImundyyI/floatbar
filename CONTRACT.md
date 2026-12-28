# FloatBar + FloatMenu shared contract (v2)

## Build
C++17, plain Win32, no runtime or framework. Direct2D (software DC render target) + DirectWrite + WIC,
drawn into a 32-bit DIB and shown with UpdateLayeredWindow. This gives true per-pixel alpha, loads no GPU
driver into the process, and costs nothing while nothing changes. Per-monitor-v2 DPI aware. Statically linked.
One .cpp per program; must build with MSVC (`cl`) and MinGW-w64.
Rule: no polling timers. A timer may exist only while something visible is changing.

## Files
`FloatBar.exe` and `FloatMenu.exe` sit in the same folder. The bar owns start at sign-in and starts the menu
(`FloatMenu.exe --background`) if the file is there, so there is one sign-in entry, not two.

## Settings
`%APPDATA%\FloatBar\settings.ini`, UTF-8, `[section]`, `key = value`. A line starting with `;` or `#` is a comment
(never treat a later `#` as one: colours use it). Unknown keys are ignored. Bad values fall back to the default.
Both programs watch the folder with a change notification and reload live. Only the bar creates the file when it is
missing. After that the only change made is the bar's picture chooser replacing one `image =` line. Relative image paths are relative to the settings folder.
`[theme]` is shared, `[bar]` and `[start]` belong to the bar, `[menu]` belongs to the menu.

    [theme]
    font        = JetBrainsMono Nerd Font, JetBrainsMono NF, JetBrains Mono, Cascadia Mono, Segoe UI
    font_size   = 13          ; DIPs, no trailing comments in the real file
    background  = #1A1B26
    opacity     = 88          ; 0-100, background only
    surface     = #2A2E42     ; hover / selected fill
    text        = #C0CAF5
    muted       = #9AA5CE
    accent      = #7AA2F7
    accent2     = #BB9AF7     ; second gradient stop
    border      = #3B4261
    radius      = 16
    animations  = true        ; also off when Windows animations are off

`font` is an ordered list; use the first installed family. All sizes are DIPs.

## Opening the menu
Window classes: `FloatBar.Window` (one per monitor), `FloatMenu.Window`. Messages via RegisterWindowMessageW:

| Message | From -> to | Meaning |
|---|---|---|
| `FloatMenu.Toggle` | bar -> menu | wParam = MAKELONG(left, top), lParam = MAKELONG(right, bottom): the start button in physical screen pixels, signed 16-bit each |
| `FloatMenu.Quit` | bar -> menu | exit now |
| `FloatBar.MenuState` | menu -> every bar | wParam 1 = open, 0 = closed; lParam = MAKELONG(x, y), a point on the menu's monitor. That monitor's bar lights its start button |

Before posting Toggle the bar calls AllowSetForegroundWindow(menu pid). The bar never takes focus
(WS_EX_NOACTIVATE). The menu must ignore a Toggle within 200 ms of closing itself, so a click on the button
closes it instead of reopening it. The menu leaves a 10 DIP gap to the bar: its bottom edge is `top - 10 DIP`.
If the menu window is missing, the bar starts `FloatMenu.exe --toggle l t r b`; if that file is missing,
it opens the normal Windows Start menu.
