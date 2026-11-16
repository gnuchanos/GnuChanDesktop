# GnuChan Desktop

A native C/Xlib desktop settings panel for wallpaper and X11 monitor configuration.
It uses `xrandr` for connected-output discovery, resolutions, monitor count,
layout positions, rotation, and primary selection. Wallpaper rendering follows
GnuChanWM's root-window/feh-style scaled wallpaper prior art and uses `feh`
(`--bg-fill` by default); a solid `#RRGGBB` background uses `xsetroot` when no
image is selected. The panel includes light, dark, GnuChan, and system themes,
a wallpaper/color preview, and a draggable monitor layout with horizontal and
vertical quick arrangements. Openbox itself does not set wallpaper.

## Requirements

- Linux / WSL with an X11 desktop session and RandR support
- C compiler and X11 development headers (`libx11-dev`) to build
- Python 3 only for `src/makefile.py` build/install commands
- X11 display server for the interactive panel
- `xrandr`
- `feh` to apply a non-empty wallpaper path
- `xsetroot` to apply a solid background color when no wallpaper is set

The panel is implemented in C and draws its controls directly with Xlib; it has
no Python, Tk, GTK, or Qt runtime dependency. It invokes external programs with
argument arrays (never a shell), validates config and monitor names, and reports
missing programs, invalid selections, and RandR failures. A wallpaper path is
treated as a filename, not a command.

## Build and configuration tests

Build and run configuration tests from the repository root:

```sh
python3 src/makefile.py test
```

The build requires a C compiler and X11 development headers.

## Install / launch

```sh
sudo python3 src/makefile.py
```

The default action compiles and installs the panel as `GnuChanDesktop` under `/usr/local/bin`; its desktop entry goes under
`/usr/share/applications` so GnuChanRunner and the desktop menu can discover it.
Launch **GnuChan Desktop** from the applications menu or run `GnuChanDesktop`.
Click the wallpaper or background color fields and type a value; use Backspace
to edit, Enter to finish, or Tab to switch fields. Click **Theme**, **Style**,
**Color**, resolution, or rotation to open a list and select the desired value.
Click **Default** or **Clear** for wallpaper selection, and drag display
rectangles to position monitors. Per-monitor controls set enable state and
primary status; use the mouse wheel or arrow keys to scroll the monitor list. An empty wallpaper field uses an available
GnuChanWM or distribution default wallpaper.
Apply and save commits the xrandr layout, applies the wallpaper/background, and
persists the settings. The installed launcher is a native executable; Python is not needed to run it.
Applying an unchanged monitor layout skips `xrandr` to avoid an unnecessary
mode-set flicker. Saved monitor positions are shifted together so the layout
starts at the X11 screen origin; legacy off-screen coordinates are corrected
when settings are next applied.
The Xlib interface draws each frame to an off-screen pixmap and copies the
completed frame to the window to prevent redraw flicker while dragging displays.

Use `python3 src/makefile.py build` to compile without installing. Distribution
packaging can override paths with `PREFIX`, `APP_DIR`, and `DESTDIR`.

## Config and login startup

Settings live in `~/.config/gnuchan-desktop/panel.conf`; the file is plain
`Key=value` with comments. String values may be quoted, as when saved by
GnuChanSettings. `wallpaper` is an image path, `background_color` is
a `#RRGGBB` color (used when the wallpaper path is empty), `theme` is one of
`system`, `light`, `dark`, or `gnuchan`, and each connected output is stored as:

```conf
monitor.DP-1=on,1920x1080,0,0,normal,yes
```

The fields are enabled (`on`/`off`), resolution (or `auto`), X, Y, rotation
(`normal`, `left`, `right`, `inverted`), and primary (`yes`/`no`). Wallpaper
styles are `fill`, `fit`, `center`, and `tile`. monitor output names and values are validated; configuration is parsed as data
only.

To restore settings at login, copy
`autostart/gnuchan-desktop-panel.desktop` into
`~/.config/autostart/gnuchan-desktop-panel.desktop`. It runs
`GnuChanDesktop --apply-saved` without opening a window. The desktop entry
can also be launched directly. Config validation without applying:

```sh
GnuChanDesktop --check-config
```

The source defaults used by GnuChanSettings are in `src/config/config.conf`.

## Version

1.2.3
