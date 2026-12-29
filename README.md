<h1 align="center">Koi</h1>
<p align="center"><strong>A small, living pond for your Wayland desktop.</strong></p>
<p align="center">
  <a href="#quick-start">Quick start</a> ·
  <a href="#desktop-support">Desktop support</a> ·
  <a href="#start-at-login">Start at login</a> ·
  <a href="#tune-the-pond">Controls</a> ·
  <a href="#troubleshooting">Troubleshooting</a>
</p>

![A red and white koi and a gold koi swimming out onto the desktop on opposite sides of the pond](docs/pond.png)

Five koi swim between lily pads. Sometimes one ventures across your desktop,
turns, and darts back into the water. Watch the point where its nose meets the
pond. A ripple bends the reflections, reaches the bank, and echoes back.

Koi draws the scene live with C and OpenGL ES. One executable contains the
shaders. It runs behind your windows, passes clicks through to the desktop,
and leaves your wallpaper settings alone.

## Quick start

You need a Linux machine with a compatible Wayland session and an EGL driver
that supports OpenGL ES 3.0. **Hyprland is optional.** Sway works too.

### 1. Install build dependencies

Use the command for your distribution. These commands assume you already
have a working desktop and graphics driver.

**Arch Linux · Omarchy**

```sh
sudo pacman -S --needed git base-devel wayland wayland-protocols libglvnd libpng
```

**Debian 12+ · Ubuntu 24.04+**

```sh
sudo apt update
sudo apt install git build-essential pkg-config libwayland-dev wayland-protocols \
    libegl-dev libgles-dev libpng-dev
```

**Fedora**

```sh
sudo dnf install git gcc make pkgconf-pkg-config wayland-devel \
    wayland-protocols-devel libglvnd-devel libpng-devel
```

<details>
<summary>Other distributions and build requirements</summary>

Use a C11 compiler (GCC or Clang), GNU Make 4.3 or newer, `awk`, `od`,
`pkg-config`, `wayland-scanner`, and the Wayland protocol XML files for
viewporter, xdg-shell and fractional-scale-v1. The layer-shell declarations
are included in [protocol/layer.xml](protocol/layer.xml).

Check that the development packages and protocol data are discoverable.

```sh
make --version
wayland-scanner --version
pkg-config --modversion wayland-client wayland-egl egl glesv2 libpng wayland-protocols
ls "$(pkg-config --variable=pkgdatadir wayland-protocols)/staging/fractional-scale/fractional-scale-v1.xml"
```

Package references include [Debian protocol data](https://packages.debian.org/bookworm/all/wayland-protocols/filelist),
[Ubuntu Wayland headers](https://packages.ubuntu.com/noble/amd64/libdevel/libwayland-dev)
and [Fedora graphics headers](https://packages.fedoraproject.org/pkgs/libglvnd/libglvnd-devel/).

</details>

### 2. Get the source

Download and extract the repository ZIP, then open a terminal in the directory
containing `Makefile`. To use Git instead, copy this repository's HTTPS clone
URL and paste it at the prompt.

```sh
printf 'Repository URL: '
read -r repo
git clone "$repo" koi-wallpaper
cd koi-wallpaper
```

### 3. Build and try it

Run these commands as your regular user in a terminal on your Wayland desktop.

```sh
make -j"$(nproc)"
./koi --check
./koi --size 480 --fps 60
```

Switch to an empty workspace. You should see a square pond in the middle of a
black background. Return to the terminal and press **Ctrl+C** to stop it.
To keep your current background around the pond, try `./koi --square-only`.

### 4. Install for your user

```sh
make install
"$HOME/.local/bin/koi" --check
```

This installs one executable at `~/.local/bin/koi`. Check for an existing
program at that path before installing. You can run the installed binary from
any directory. Installation does not enable autostart.

## Desktop support

Koi asks the compositor for a click-through surface on the bottom layer.
The compositor chooses **one output**. There is no per-monitor selector.

| Environment | What to expect |
| --- | --- |
| Hyprland, including Omarchy | Use the [Hyprland startup instructions](#start-at-login). No plugin or separate wallpaper daemon is needed. |
| Sway | Both desktop and square-only modes have been exercised on a headless Sway output at 1.5× scale. |
| Other Wayland compositors | Run `./koi --check` in that session. If it passes, start `./koi` to test graphics and layer placement. |
| X11 or a terminal without a Wayland session | The live wallpaper requires Wayland. [PNG snapshots](#save-a-still) can run without a desktop on supported EGL drivers. |

The check queries the registry without drawing anything. Koi needs
`wl_compositor`, [`zwlr_layer_shell_v1`](https://wayland.app/protocols/wlr-layer-shell-unstable-v1)
and [`wp_viewporter`](https://wayland.app/protocols/viewporter).
`wp_fractional_scale_manager_v1` is optional at runtime. When present, Koi
renders at the compositor's preferred scale. Otherwise it uses 1×.
The graphics driver is tested when a render starts.

## Start at login

Run `make install` first. Choose **one** example below, using the file your
session already loads. Stop any manual copy before testing startup.

### Hyprland with Lua

Add this to `~/.config/hypr/hyprland.lua`. On Omarchy you can put the same
block in `~/.config/hypr/autostart.lua` if your main config loads it.

```lua
hl.on("hyprland.start", function()
    hl.exec_cmd('"$HOME/.local/bin/koi" --size 480 --fps 60')
end)
```

If you already have a `hyprland.start` handler, add just the `hl.exec_cmd`
line inside it. See the [Hyprland autostart guide](https://wiki.hypr.land/configuring/core/autostart/).

### Hyprland with a legacy .conf file

If your session still uses [Hyprlang](https://wiki.hypr.land/0.54.0/Configuring/Keywords/),
add this line to `~/.config/hypr/hyprland.conf`.

```ini
exec-once = ~/.local/bin/koi --size 480 --fps 60
```

For either Hyprland configuration, check for errors after saving.

```sh
hyprctl reload
hyprctl configerrors
```

The startup command runs at the next login. To see the result immediately,
run `"$HOME/.local/bin/koi" --size 480 --fps 60` in a terminal.

### Sway

Add this line to [your Sway config](https://man.archlinux.org/man/sway.5.en) at `~/.config/sway/config` and start a new session.

```text
exec ~/.local/bin/koi --size 480 --fps 60
```

## Tune the pond

| Try this from the build directory | Result |
| --- | --- |
| `./koi` | 480 logical pixels, black surround, 60 fps cap and a fresh random seed |
| `./koi --size 720` | A larger pond, 1080 physical pixels across at 1.5× scale |
| `./koi --size 360 --fps 30 --stats` | Smaller pond, lower frame cap and a performance report on exit |
| `./koi --square-only --size 480` | Show your existing wallpaper around the square and keep the fish inside |
| `./koi --seed 41` | Repeat a particular swim pattern on the same layout |
| `./koi --help` | Show all switches and ranges |

Combine settings freely. The size range is 120–2160 and the frame cap is
10–120. Full desktop mode fits the square to the output and allows trips
only where there is room to turn. Each koi has its own timer. Several may
leave together, spend 5–10 seconds outside, then dash back. A dragonfly
occasionally flies in and lands on a lily pad.

### From sunrise to night

![Four renders of the pond in warm morning light, bright teal daylight, gold evening light and deep blue night](docs/lighting.png)

| Around sunrise | Midday | Around sunset | Night |
| :---: | :---: | :---: | :---: |
| Soft amber | Bright teal | Golden reflections | Deep blue |

The colours follow **your KDE sunrise and sunset**: Koi reads the transition
times published by KDE's Night Light (from your location or fixed schedule) on
the session D-Bus, and shades the pond relative to those times. If KDE's Night
Light isn't available, it falls back to 06:30 sunrise and 17:30 sunset.
Motion uses a separate monotonic clock, so sleeping, waking or changing time
zones affects the light without skipping the fish forward.

### Save a still

Recreate the opening illustration's layout and motion, or save a square
close-up. Both commands render a PNG and exit.

```sh
./koi --seed 41 --size 500 --desktop 1440x580 --seconds 12 --snapshot pond.png
./koi --size 1080 --seconds 5 --snapshot closeup.png
```

Snapshot sizes are physical pixels, with a default side of 720.
`--desktop WIDTHxHEIGHT` sets the canvas (120–8192 per side) and must
fit the pond. `--seconds` advances motion by 0–600 whole seconds. Lighting
still follows the current local time. Snapshots use surfaceless Mesa EGL
and capture only Koi's own rendering.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| Cannot connect to Wayland | Use a terminal inside the graphical session. Check `echo "$WAYLAND_DISPLAY"` and run Koi as the logged-in desktop user. |
| A required interface is missing | Read `./koi --check`. The running compositor must expose each required protocol. Installing protocol XML files only helps the build. |
| Missing `fractional-scale-v1.xml` or `wayland-scanner` | Check the development packages above and run the commands under **Other distributions**. Older protocol packages may need an upgrade. |
| EGL or OpenGL ES error | Check your graphics driver for Wayland EGL and OpenGL ES 3. Try `LIBGL_ALWAYS_SOFTWARE=1 ./koi --snapshot test.png` with Mesa to isolate a driver issue. |
| High CPU use | Check the printed renderer. `llvmpipe` means software rendering. Try `--fps 30 --size 360` and check GPU acceleration. `--stats` excludes compositor and GPU work. |
| No pond or multiple copies | Try a blank workspace on each monitor. Check `pgrep -ax koi` and review competing layers or duplicate autostart entries. On Hyprland, look for `koi-pond` in `hyprctl layers`. |
| Fish stay inside | Omit `--square-only` and use a smaller `--size` to give them space. Departure times and directions vary. |
| Works manually but not at login | Verify the installed path, use the syntax for the loaded configuration file and log in again. A config reload alone does not rerun startup handlers. |

## Update or remove

For a Git checkout, update from the project directory and restart Koi
to load the new executable.

```sh
git pull --ff-only
make clean
make -j"$(nproc)"
make install
```

To remove Koi, delete your autostart entry. Stop the foreground process
with **Ctrl+C**. For an autostarted instance, use `pgrep -ax koi` to find
its process ID, then run `kill -TERM PID` with that number.

```sh
make uninstall
make clean
```

`make uninstall` removes the installed binary. `make clean` removes the
local build products. If you used a custom `PREFIX` during installation,
use the same value for removal.

## Inside Koi

The fish have flexible spines, the ripples reflect at the banks, and the
renderer draws individual strokes at display resolution. See the
[development guide](docs/development.md) for the code map, rendering details
and tests.

## Plasma wallpaper plugin

Koi is split into a shared `koi-core` library and two frontends:

- The standalone `koi` executable remains available for non-KDE Wayland compositors, snapshots and CLI use.
- A Plasma 6 wallpaper package (`org.kde.koi`) renders the pond directly inside Plasma. After `make install`, select **Koi Pond** under **System Settings → Wallpaper**. The plugin follows Plasma's desktop, Activity, Show Desktop and output lifecycle, and only receives pointer interaction while the wallpaper is exposed. Its settings (grid, frame rate, seed and cursor interaction) are available in the wallpaper configuration panel.

Both are built by the CMake project (`make` is a wrapper around CMake). Building the Plasma plugin requires Qt 6 Quick/OpenGL development files; if Qt 6 is unavailable, the standalone executable still builds.

## Local patch: one full-desktop rectangular pond across all monitors

This checkout widens the pond to fill the entire desktop (no square or black
surround) and runs **one shared simulation** across every Wayland output.
A single `koi` process creates one click-through layer surface per monitor,
each showing its own viewport into the same pond, so the fish, ripples and
plants swim continuously across monitor boundaries.

- Run `./koi` (or `./koi --fps 30 --stats`) to fill all outputs with one pond.
  `zxdg_output_manager_v1` supplies each monitor's logical position and size;
  `wl_output.geometry` is the fallback.
- `--grid N` sets the maximum simulation cells along the pond height
  (32–512, default 160); higher is sharper but costs more GPU time.
- `--output NAME` restricts the pond to one Wayland output by name (e.g.
  `HDMI-A-1`, `DP-4`) or index; `./koi --check` lists available outputs.
- Outputs are tracked dynamically: disabling and re-enabling a monitor (for
  example when Sunshine switches the display mode) closes only that monitor's
  layer surface and recreates it with the new mode/geometry when it returns,
  keeping the shared pond visible on the other monitors throughout.
  `KOI_DEBUG=1` logs Wayland output and surface events to stderr.
- Moving the mouse over the visible pond leaves ripples in the water and draws
  nearby fish toward the cursor (they veer away just before touching it).
  Interaction pauses while the cursor is over an application window or panel,
  where the pond is hidden. On KDE Plasma, a tiny read-only KWin script
  reports `workspace.cursorPos` and the window under the pointer to a helper
  process, so pointer tracking works across Wayland windows and the desktop; no pointer
  grab, focus change, cursor modification or input interception is used, and
  click-through and fullscreen pausing are unaffected. If KWin scripting is
  unavailable, Koi falls back to `XQueryPointer` on XWayland's root window
  when `libX11` is present. Without either backend, cursor interaction simply
  stays inactive. Disable it explicitly with `--no-cursor` or `KOI_CURSOR=0`.
- Lighting follows KDE's configured sunrise/sunset via `org.kde.KWin.NightLight`
  on the session bus (`dbus-1` is optional at build time; without Night Light
  Koi falls back to fixed 06:30 / 17:30 times).
- `--size` now applies to `--square-only` and `--snapshot` only; `--desktop
  WxH --snapshot FILE` renders a rectangular still of the whole canvas.
- Excursions outside the pond are disabled because the pond covers the
  surface. `--square-only` still shows a centered square over your wallpaper.
- To discard this patch, run `git checkout -- . && make clean && make`.
