// The first settings.ini. Written once, when no file exists.
extern const char* const kDefaultSettings;
const char* const kDefaultSettings = R"INI(; FloatBar settings. Save this file and the bar updates straight away.
; Sizes are in pixels at 100% scaling. Colours are #RRGGBB.
; Delete a line to go back to its default. Delete the file to start again.

[theme]
; Shared with the start menu. The first font in the list that is installed is used.
font = JetBrainsMono Nerd Font, JetBrainsMono NF, JetBrains Mono, Cascadia Mono, Segoe UI
font_size = 13
background = #1A1B26
; How solid the background is, 0 to 100
opacity = 88
; Hover and selection
surface = #2A2E42
text = #C0CAF5
muted = #9AA5CE
; The accent colours are blended together
accent = #7AA2F7
accent2 = #BB9AF7
border = #3B4261
; Corner roundness
radius = 16
; Hover movement. This does not affect the start button GIF, see gif_play.
animations = true

[bar]
; bottom or top
position = bottom
; all = a bar on every monitor, main = only the main one
monitors = all
; all = every bar lists every window, monitor = only the windows on its own monitor
show_windows = all
; fill = full width, fit = a dock only as wide as it needs to be
width = fill
; Where running apps that are not pinned sit: left or center. Pinned apps stay beside the start button.
align = left
height = 48
; Gap around the floating bar. 0 = attached to the edge
margin = 10
icon_size = 24
; true = show window names beside the icons
show_titles = false
shadow = true
gradient_border = true
; Background picture: PNG, JPG, BMP or GIF (first frame).
; A full path, or a path starting from this folder. Right-click the bar to pick one.
image =
; cover, stretch or tile
image_fit = cover
image_opacity = 100
; How much the background colour covers the picture, so text stays readable
image_dim = 35
; 24-hour HH:mm, 12-hour h:mm tt, with seconds HH:mm:ss. Seconds cost a repaint every second.
clock = HH:mm
; Leave empty for no date
date = ddd d MMM
; Apps that stay on the bar, in this order, separated by commas. Right-click an app to pin or unpin it,
; and drag to reorder.
; You can also type program names or full paths here.
pinned = explorer.exe
; An arrow that opens the hidden tray icons, such as Steam and Discord
tray_button = true
; Sound, network and brightness
quick_settings_button = true
; Only appears on a device with a battery
battery = true
; Keep maximised windows clear of the bar
reserve_space = true
; Hide the Windows taskbar while FloatBar runs
hide_windows_taskbar = true

[start]
; Animated GIF, PNG, JPG or ICO. Empty = built-in icon. Right-click the bar to pick one.
image =
; Or a Nerd Font symbol by its code, such as F17C (Tux), F303 (Arch), F31B (Ubuntu), F313 (NixOS)
glyph =
size = 32
; always, hover or never
gif_play = always
; Higher is smoother and uses more CPU, 1 to 30
gif_max_fps = 15

[style]
; true = separate floating sections for apps, music, usage and clock. false = one bar
pills = true
; Gap between the sections
pill_gap = 8
; Apps under the mouse: dock (rise and grow, neighbours too), lift, grow or none
hover_effect = dock
; A soft light under the app you are using
accent_glow = true

[stats]
; Each of these can be switched off with false, or by right-clicking the bar
cpu = true
ram = true
gpu = true
; Download and upload speed with a small graph
network = true
; How often they update, in seconds
seconds = 2

[music]
; Title, artist and cover of what is playing. Appears only while a player is open
now_playing = true
album_art = true
; Previous, play and next
buttons = true
; The most room the title may take
title_width = 150
; Bars that move with the sound. The part that uses the most CPU
visualiser = true
; Higher is smoother and uses more CPU, 5 to 30
visualiser_fps = 20

[weather]
show = true
; Your city, such as Paris or Paris, Texas. It is sent to open-meteo.com to get the weather, and nowhere else
city =
; celsius or fahrenheit
units = celsius
; How often it updates, in minutes, 15 or more
minutes = 30

[menu]
; Used by FloatMenu.exe.
; Opens the menu. Examples: Alt+F1, Ctrl+Space, Win+F2, none
hotkey = Alt+F1
; true = the Windows key opens this menu instead of the Windows one
replace_windows_key = true
; button = above the bar's start button, center = middle of the screen
position = button
width = 680
height = 580
; First page shown: favourites, frequent or all
view = favourites
columns = 4
icon_size = 40
; Text at the top. Empty = you@your-pc
title =
; Optional picture behind the menu (PNG, JPG, GIF first frame), and how much the background colour covers it, 0-100
background_image =
image_dim = 70
; Ask for a second click before restart, shut down and sign out
confirm_power = true
hide_uninstallers = true
; Left column shortcuts, as Name|target, separated by commas
places = Files|shell:MyComputerFolder, Documents|shell:Personal, Downloads|shell:Downloads, Pictures|shell:My Pictures, Terminal|wt.exe, Settings|ms-settings:
)INI";
