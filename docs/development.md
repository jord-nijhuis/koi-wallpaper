# How Koi is built

[Back to setup](../README.md) · [Build root](../CMakeLists.txt) · [Simulation tests](../tests/test_swim.c)

Koi is a shared C simulation with two frontends and a CMake-driven build.

## Repository layout

```text
CMakeLists.txt          root project, options, subprojects, CTest
cmake/EmbedShader.cmake converts shader sources into C include arrays
src/core/               shared simulation library (Koi::Core)
  koi_core.h/.c         public C API, frame snapshot, cursor/palette helpers
  koi_render.h/.c       shared OpenGL 3.3 renderer (dispatch table based)
  swim.h                fish kinematics and steering
  excursion.h           trips, ripples, cursor step, dragonfly scheduling
  flight.h              dragonfly path and lily-pad geometry
  water.h               damped wave heightmap
src/wayland/            standalone Wayland/EGL frontend
  main.c                small entry point/orchestration
  options.c             getopt_long CLI parsing and help
  common.c              utility/timeout/signal helpers
  lighting.c            KDE Night Light D-Bus palette lookup
  cursor.c              KWin pointer helper and XWayland fallback
  renderer.c            EGL OpenGL 3.3 Core context and snapshot readback
  desktop.c             Wayland outputs, layer surfaces, layout and run loop
src/plasma/             Plasma 6 wallpaper plugin
  plugin.cpp            QML extension registration
  koi_wallpaper_item.*  QQuickFramebufferObject renderer and pointer filter
  package/org.kde.koi/  metadata, config schema, QML wallpaper/config UI
shaders/                pond.frag (simulation pass) and dots.frag (present pass)
protocol/layer.xml      layer-shell declarations for the standalone client
tests/                  test_swim.c, test_core.c, CheckSnapshot.cmake
```

Each source directory is an independent CMake subproject:

- `src/core/CMakeLists.txt` builds `koi-core` (`Koi::Core` alias), including
  the shared GL renderer, and generates `pond.inc` / `dots.inc`.
- `src/wayland/CMakeLists.txt` finds Wayland/EGL/OpenGL/PNG (and optional
  DBus/X11) and generates protocol bindings.
- `src/plasma/CMakeLists.txt` finds Qt 6 Quick/Gui/OpenGL/Qml/DBus, builds the
  QML plugin library, and installs the wallpaper package under
  `share/plasma/wallpapers/org.kde.koi`.

Root options:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    -DKOI_BUILD_WAYLAND=ON -DKOI_BUILD_PLASMA=ON
```

## Simulation core

1. [`koi_core_init`](../src/core/koi_core.c) resets and spawns the fish.
2. [`koi_core_advance`](../src/core/koi_core.c) advances fixed 1/120-second
   simulation steps, moving fish, steering, updating water and scheduling
   excursions.
3. [`koi_core_frame`](../src/core/koi_core.c) returns a self-contained snapshot
   of the simulation state for rendering: joints, traits, dragonfly, pads,
   water pixels and visitor bitmask.
4. Cursor input enters through `koi_core_cursor_set(px, py, active)` in pond
   coordinates; the core emits ripples and fish curiosity while active.
   `koi_core_feed(px, py)` drops a pinch of flakes at a water position; fish
   target and eat them, new excursions pause while food remains, and uneaten
   flakes fade after ten seconds.
5. Floating plant clusters (`pad_pose` and `lotus` in the frame snapshot)
   drift slowly across the pond, exit at the edges and are replaced by new
   pads entering from an edge. A damped spring adds ripple-driven motion and
   tilt from the water gradient. Lily and lotus rendering uses these live
   poses, and the dragonfly tracks its pad's live pose while
   landing/perched.
6. `koi_core_set_aspect` keeps the water lattice square in physical space;
   `koi_core_palette` provides the sunrise/sunset lighting palette.

The core has no Wayland, EGL or Qt dependencies and is testable headlessly.

## Rendering pipeline

Both frontends use the same shader files, embedded into C arrays at build time
and driven by the shared `koi_render` pipeline in `src/core`:

1. `pond.frag` simulates pond pigment and stroke marks into two low-resolution
   render targets (colors and marks), using fish spines, the water heightmap
   and the food snapshot. Food is drawn beneath the surface on the same grid
   cells as the fish, cooling and shrinking as it sinks.
2. `dots.frag` resolves those marks into final output pixels at display
   resolution.

The shared renderer takes a `KoiGL` function-pointer table:
- standalone fills it from `eglGetProcAddress`/`dlsym` after requesting an
  OpenGL 3.3 Core context via EGL;
- Plasma fills it with wrappers around `QOpenGLFunctions_3_3_Core`.

Both frontends use `#version 330 core` shaders directly. `koi_render` owns
shader compilation, noise/water textures, the simulation FBO, grid
configuration, frame upload, simulation pass and final presentation pass.
Frontends only own surface/window lifecycles, target viewport selection,
lighting data and (for standalone) PNG readback.

### Standalone Wayland frontend

- Creates one `zwlr_layer_surface_v1` per output on the `desktop` scope so KWin
  treats it as wallpaper/desktop content.
- Uses `xdg-output` logical layout to give each output a viewport into one
  shared pond.
- Renders on the GPU with EGL/OpenGL 3.3 Core and submits frames to Wayland.
- Handles frame callbacks defensively: pending callbacks are tracked per output
  and re-presented if a suspend/DPMS cycle loses them.
- On KDE, a small KWin script reports pointer position and whether the pointer
  is over an application window/panel; elsewhere an optional XWayland
  `XQueryPointer` fallback is used.
- The live loop uses `--fps`, `--grid`, `--output`, and cursor options; the
  snapshot mode uses surfaceless EGL and `--snapshot`.

### Plasma wallpaper plugin

- `KoiWallpaperItem` is a `QQuickFramebufferObject` embedded in Plasma's
  `WallpaperItem` QML root.
- Each output wallpaper item has its own GL resources and draws its viewport
  from the shared `Koi::Core` simulation state, giving one continuous pond
  across monitors.
- Pointer hover events are observed on each output's `QQuickWindow` through an
  event filter, because Plasma's desktop containment sits above the wallpaper
  item. This tracks the pointer only while the desktop window is exposed and
  clears state on leave. The same filter watches for short, unmodified left
  clicks on the background without consuming them, ignores drags, icons and
  widgets, and maps the click into pond coordinates for `koi_core_feed`.
- Square-only mode renders a centered square pond on each output over the
  configured surround color. The simulation grid expands around the square
  with margin-based room for excursions; `pond.frag` keeps water and plants
  inside the square while drawing traveling fish and the dragonfly in the
  surround, and `dots.frag` composites those marks over the background color.
  Pointer coordinates are mapped inside the square, and toggling the mode
  reinitializes the simulation so pond coordinates stay valid.
- KDE Night Light transitions are read via QtDBus on the GUI thread and cached
  for the render thread's lighting uniform.
- QML config (`contents/config/main.xml` + `config.qml`) exposes grid, fps,
  seed, and mouse interaction (ripples, curious fish and click feeding) in
  Plasma's wallpaper settings.
- Because it is Plasma's own wallpaper, Show Desktop, lock screen, Activities
  and virtual desktops are handled by Plasma/KWin naturally.

## Tests and checks

CTest is the primary test entry point:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Current CTest cases:

- `simulation` — `tests/test_swim.c`, long-running headless simulation
  regression covering 20 seeds, layout margins, trips, returns, dragonfly,
  cursor behavior and deterministic replay.
- `core` — `tests/test_core.c`, tests the public core API: initialization,
  advancement, frame integrity, determinism, noise isolation, cursor pulses,
  click feeding and cleanup, aspect resizing, floating-plant
  drift/lotus attachment/ripple response and palette output.
- `snapshot` — runs the standalone binary's PNG snapshot mode and verifies the
  PNG signature and file size.
- `cli_help` — verifies the standalone help output.

Additional integration targets:

```sh
cmake --build build --target snapshots
KOI=./build/koi sh tests/wayland.sh   # requires Sway
```

`tests/wayland.sh` starts a private headless Sway compositor and verifies both
full-desktop and square-only layouts present multiple frames.

## Install layout

With `cmake --install build --prefix "$HOME/.local"`:

```text
bin/koi                                              standalone executable
share/plasma/wallpapers/org.kde.koi/metadata.json    Plasma wallpaper package
share/plasma/wallpapers/org.kde.koi/contents/...     QML, config and plugin .so
```

The Plasma package's QML imports its local `KoiBackend` extension plugin from
`contents/ui/KoiBackend`, so no system-wide QML module install is required.

## Where to make changes

| Goal | Where |
| --- | --- |
| Fish steering, swimming, spines | [src/core/swim.h](../src/core/swim.h) |
| Trips, ripples, cursor/excursion timing | [src/core/excursion.h](../src/core/excursion.h) |
| Water wave solver | [src/core/water.h](../src/core/water.h) |
| Public core API / frame bounds | [src/core/koi_core.c](../src/core/koi_core.c) |
| Shading and colour | [shaders/pond.frag](../shaders/pond.frag), [shaders/dots.frag](../shaders/dots.frag) |
| Standalone Wayland outputs/snapshots | [src/wayland/main.c](../src/wayland/main.c) |
| Plasma renderer and pointer tracking | [src/plasma/koi_wallpaper_item.cpp](../src/plasma/koi_wallpaper_item.cpp) |
| Plasma settings, square mode and package | [src/plasma/package/org.kde.koi](../src/plasma/package/org.kde.koi), [src/plasma/koi_wallpaper_item.cpp](../src/plasma/koi_wallpaper_item.cpp) |
| Build options and subprojects | [CMakeLists.txt](../CMakeLists.txt), `src/*/CMakeLists.txt` |
| Tests | [tests/](../tests) |
