<h1 align="center">Koi</h1>
<p align="center"><strong>A small, living pond for your desktop.</strong></p>

Five koi swim between lily pads, leaving ripples in shared water. A dragonfly
visits the pond. Moving the cursor over the exposed water leaves ripples and
attracts nearby fish, and clicking exposed water drops fish food that brings
the school over to feed. Koi is built around a shared C simulation core with
two frontends:

- **Plasma wallpaper plugin** — first-class Plasma 6 wallpaper integration.
- **Standalone `koi` binary** — Wayland client for non-KDE compositors, plus
  offline PNG snapshots and CLI use.

Koi renders with OpenGL 3.3 Core and ships its shaders inside the compiled
frontends.

![A red and white koi and a gold koi swimming out onto the desktop on opposite sides of the pond](docs/pond.png)

## Plasma wallpaper plugin

The Plasma plugin renders Koi directly inside Plasma using Qt Quick and
Plasma's wallpaper API. It handles desktop switching, Activities, Show Desktop,
output changes and pointer exposure through Plasma itself, so it does not need
a separate wallpaper process or autostart helper.

### Install and enable

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
cmake --install build --prefix "$HOME/.local"
```

This installs:

- `$HOME/.local/bin/koi` — standalone CLI/client
- `$HOME/.local/share/plasma/wallpapers/org.kde.koi` — Plasma wallpaper package

Open **System Settings → Wallpaper**, select **Koi Pond**, and apply it. If
you previously ran the standalone Koi client at login, disable or remove that
autostart entry so it does not draw a separate wallpaper surface on top of
Plasma.

The wallpaper configuration panel exposes:

- **Simulation grid** — maximum simulation cells along pond height
- **Frame rate** — target frame rate
- **Seed** — swim pattern seed (`0` chooses a random seed)
- **Mouse interaction** — cursor ripples, curious fish, and click-to-feed
- **Square only** — show a centered square pond on every output
- **Square size** — side length of the square in logical pixels
- **Surround color** — background color around the square (default black)

The pond spans all active outputs with one shared simulation. In square-only
mode each output gets a centered square pond over the configured surround
color; fish excursions and visiting dragonflies can cross the square edge into
the surround rather than being clipped to the square. Mouse interaction is
active only while the pointer is over the exposed desktop or square pond, and
Show Desktop (`Meta+D`) leaves the pond visible. Click feeding observes bare
left-clicks on exposed water without consuming them, so normal desktop clicks
still work; in square-only mode clicks on the surround are ignored. Disabling
Mouse interaction turns off ripples, curious fish and click feeding together.
Lily pads and their lotus blossoms drift slowly across the water, leaving and
re-entering at the pond edges as new pads drift in, and respond subtly to
water ripples with damped spring motion; visiting dragonflies track their
landing pad. Lighting follows KDE's Night Light sunrise/sunset configuration
when available.

## Standalone Wayland client

The standalone binary remains useful on non-KDE compositors such as Sway or
Hyprland, and for snapshots:

```sh
./build/koi --check
./build/koi --fps 30 --grid 128
```

It creates click-through bottom-layer Wayland surfaces, one per output, all
showing viewports into the same pond. Because those surfaces never take
pointer input, click feeding is only available in the Plasma wallpaper plugin.
On KDE the standalone client reads the pointer through a read-only KWin script;
on other compositors it falls back to the XWayland root pointer when available. It supports output hot-plug and recovers stalled frame
callbacks after suspend/resume.

### Options

```text
koi [options]
  koi --check          Check required Wayland protocols without opening a surface
  koi [options]        Start the wallpaper, press Ctrl+C to stop

  --size N             Square side for --square-only / snapshots, 120..2160
  --grid N             Max simulation cells along pond height, 32..512 (default 160)
  --output NAME        Restrict the pond to one output by name or index
  --fps N              Frame cap, 10..120 (default 60)
  --square-only        Keep the existing background around the pond
  --no-cursor          Disable cursor ripples and fish curiosity
  --seed N             Repeat a swim pattern (default random)
  --stats              Report frame rate and client CPU use on exit

  --snapshot FILE      Save a PNG (default 720x720 physical pixels) and exit
  --seconds N          Simulate 0..600 seconds before the snapshot
  --desktop WxH        Include the surrounding canvas in the snapshot
```

Snapshots use surfaceless EGL and exit without opening a desktop surface:

```sh
./build/koi --seed 41 --size 500 --desktop 1440x580 --seconds 12 --snapshot pond.png
./build/koi --size 1080 --seconds 5 --snapshot closeup.png
```

`KOI_CURSOR=0` disables cursor interaction for the standalone client.
`KOI_DEBUG=1` logs standalone Wayland output and surface events.

## Requirements

### Core and standalone client

- C11 compiler, CMake 3.20 or newer, pkg-config
- Wayland client, EGL, OpenGL 3.3 Core, libpng, `wayland-scanner`
- Wayland protocol XML files for viewporter, xdg-shell, fractional-scale and
  xdg-output
- Optional: `dbus-1` for KDE lighting/cursor helpers, `libX11` for the XWayland
  cursor fallback

For example on Arch Linux:

```sh
sudo pacman -S --needed cmake pkgconf wayland wayland-protocols libglvnd libpng
```

Debian/Ubuntu:

```sh
sudo apt update
sudo apt install build-essential cmake pkg-config libwayland-dev wayland-protocols \
    libegl-dev libgl-dev libpng-dev
```

### Plasma plugin

Building the wallpaper plugin additionally requires Qt 6 development files for
Quick, GUI, OpenGL, QML and DBus. Package names vary by distribution, for
example `qt6-base` + `qt6-declarative` on Arch, or `qt6-base-dev` +
`qt6-declarative-dev` on Debian/Ubuntu.

If Qt 6 development files are not available, CMake prints a status message and
skips the Plasma plugin while still building the standalone client. Use
`-DKOI_BUILD_PLASMA=OFF` to disable it explicitly, or
`-DKOI_BUILD_WAYLAND=OFF` to build only the plugin.

## Architecture

```text
src/
  core/       shared simulation, water solver, shader embedding and shared
              OpenGL 3.3 renderer (koi_render.c)
  wayland/    standalone Wayland/EGL frontend ("koi" executable), split into
              main, options, common, lighting, cursor, renderer and desktop
  plasma/     Plasma 6 wallpaper plugin (Qt Quick FBO frontend + package)
shaders/      pond.frag and dots.frag shared by both frontends
protocol/     layer-shell XML used by the standalone client
tests/        simulation regression, core API, snapshot and CLI tests
cmake/        CMake helper scripts
```

The build uses independent CMake subprojects:

- `src/core` — `Koi::Core` static library
- `src/wayland` — standalone executable and Wayland protocol generation
- `src/plasma` — Qt6 QML/OpenGL plugin and Plasma wallpaper package
- `tests` — CTest targets

## Tests

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

The CTest suite covers fish/ripple simulation behavior, the public core API
(cursor state, click feeding and food cleanup, aspect changes, floating-plant
drift and ripple response, palette, noise determinism), CLI help, and a
snapshot PNG validation run.

To generate the four reference snapshots under `build/`:

```sh
cmake --build build --target snapshots
```

For a live headless Wayland integration check (requires Sway):

```sh
KOI=./build/koi sh tests/wayland.sh
```

The script starts a private headless Sway server, checks advertised protocols,
and verifies that both full desktop and square-only modes present frames.

## Inside Koi

- [Development guide](docs/development.md) — code map, rendering pipeline,
  architecture and test details.
- Settings and appearance are configured through Plasma's wallpaper panel or
  the standalone CLI options above.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| Plasma plugin missing from Wallpaper settings | Re-run CMake configure; look for the “Skipping Plasma wallpaper plugin” message. Install Qt 6 Quick/OpenGL/DBus development files, then reinstall. |
| Standalone says Wayland is unavailable | Run Koi from a terminal inside the graphical session and check `WAYLAND_DISPLAY` / `XDG_RUNTIME_DIR`. |
| Cursor interaction inactive in Plasma | Ensure it is enabled in the wallpaper settings. Interaction pauses over application windows and panels and resumes over exposed desktop. |
| Standalone cursor interaction inactive | Check `KOI_CURSOR=0` is not set and try running with `KOI_DEBUG=1`. On KDE, the read-only KWin script is loaded automatically. |
| Show Desktop hides the pond in standalone mode | Use the Plasma wallpaper plugin for native Show Desktop behaviour, or keep Koi on a visible desktop surface. |
| Fish frozen after resume or output changes | Update to the latest build; the standalone client recovers stalled frame callbacks and recreates surfaces on output changes. |
| Two ponds or duplicated processes | Disable any old standalone Koi autostart entry when using the Plasma wallpaper plugin. |
| Missing `fractional-scale-v1.xml` | Install a newer `wayland-protocols` package. |

## License

Koi is distributed under the GPLv2+ license. See the plugin metadata and
project source for details.
