# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

`smartmet-qdless` is an interactive UTF-8 terminal viewer for SmartMet
querydata (.sqd) files. It renders gridded weather data as a quadrant-block
raster, with coastline overlay, palette-driven colour fills (using the FMI
wms-conf colour ramps), animation, mouse-driven panning / zoom,
click-to-probe time-series, place search, wind arrows, lat/lon graticule,
PNG export and cross-section views across pressure / height levels.

The project was split out of `smartmet-qdtools` so it can take a dependency
on `smartmet-library-grid-files` (for GRIB / NetCDF input) without pulling
grid-files into qdtools.

## Build commands

```bash
make -j all          # Build qdless and qdless-gui
make test            # Run test suite
make format          # clang-format all source
make clean           # Clean build artifacts
make rpm             # Build RPM package
make install         # Install to $PREFIX/bin (default /usr/bin)
```

## Build architecture

- `main/qdless.cpp` — entry point (boost::program_options arg parsing)
- `source/Qdless*.cpp` — implementation
- `include/Qdless*.h` — headers
- `palettes/*.json` — pre-baked colour palettes (run scripts/wmsconf2palette.py to regenerate from wms-conf)
- `cnf/qdless.conf` — parameter-name → palette-name mapping (JSON)
- `data/cities1000.tsv` — GeoNames cities for the place-search popup
- `scripts/wmsconf2palette.py` — manual conversion from wms-conf to palette JSON

The Makefile builds two binaries, `qdless` and the `-X` window front end
`qdless-gui` (`gui/`); there is no shared library output.

## Graphical window (`-X`, `qdless-gui`)

`qdless -X` execs `qdless-gui -- /proc/self/exe <args minus -X>`
(`execGuiWindow` in `main/qdless.cpp`). `qdless-gui` is a separate binary in
its own RPM subpackage (`smartmet-qdless-gui`) so the main package does not
pull in GTK. It is a GTK3 + Cairo + Pango window containing a minimal
terminal emulator that runs the unchanged qdless on a pty. qdless only
notices through the environment: `QDLESS_GUI=1` makes it default to Kitty
graphics, `QDLESS_KITTY_SHM=1` sends frames as POSIX shm objects
(`/qdless-<pid>-<n>`, Kitty `t=s`) instead of base64, and
`QDLESS_GUI_POINTER` names a shm seqlock with the pixel pointer position
(`include/QdlessGuiPointer.h`, read through `App::preciseCell`).

Pixel resolution in the other views comes from `App::rasterGrid()` (one
sub-pixel per screen pixel in Kitty/Sixel mode) and `App::emitRaster()`.
Block-glyph output must stay byte-identical: compare `--dump`, `--dump
--globe` and `--dump --3d` before and after changing a renderer.

`gui/` file map:

- `VtScreen` cell grid, scrolling, alt screen, image tiles; `VtParser` the
  escape-sequence state machine, modes and device replies
- `KittyGraphics` Kitty APC commands and the image store; `Terminal.h` ties
  them together and defines the child environment
- `KeyEncoder` keys and mouse to xterm bytes; `GdkKeys` GDK to `KeyEvent`
- `PtyChild` forkpty, resize, I/O, child cleanup (incl. leftover shm)
- `Mosaic` block/sextant/braille glyphs as geometry (no font needed);
  `ScreenPainter` paints the grid with Cairo/Pango
- `GtkView` the window; `main.cpp` options and the headless `--snapshot`

Tests: `test/*Test.cpp` unit tests, and `test/gui-snapshot.sh` which drives
qdless through `qdless-gui --snapshot` and, under a headless weston, the real
window (`--selftest`). `test/gui-manual.md` lists what needs a person.

## Browsing the "masala" forecast archive (`--catalog`)

`--catalog` browses a SmartMet/radon file store laid out as
`<root>/<producer>/<reftime>/<geometry>/<leadtime>/<param-file>`, where each
leaf file holds one `(parameter, level, timestep)` slice and all metadata is
encoded in the path + filename (radon convention
`PARAM_LEVELTYPE_LEVEL_PROJ_NX_NY_SCAN_FFF.ext`).

```bash
./qdless --catalog /masala/datasets                              # interactive picker
./qdless --catalog /masala/datasets/131/202606130000/ECEUR0100   # open a cube directly
./qdless --catalog <cube-dir> -p T-K -l 60 --dump                # headless one-frame
```

- Pointed **above a cube**, it opens a lazy Miller-column picker (producer →
  reference time → geometry); pointed **at a cube** (a geometry dir with numeric
  leadtime subdirs, or a leaf of param files) it opens that cube. The picker
  uses the standard `popupMenu` (auto `[1]..[9]/[a]..[z]` hotkeys); each entry
  whose full path maps to a known model is annotated with the model name
  (`131/   ECG`) via `MasalaCatalog::modelNameForPath` — a built-in table keyed
  by the radon producer-id / mount paths, matched exactly or as a trailing path
  suffix (so a relocated root still resolves) and treating `-`/`_` as
  equivalent. The picker clears the screen (`UI::clearBackground`) before each
  menu so stepping back to a smaller menu doesn't leave the previous box
  ghosting. Navigation: ↑/↓ move, **→ or Enter** opens the highlighted entry,
  **← steps back up** a level (no scrolling to ".."), Esc/q cancels — the ←/→
  behaviour comes from `popupMenu`'s `arrowNav` flag (Left returns
  `UI::kPopupNavLeft`, Right acts like Enter). Once a cube is open, **`[D]`**
  re-opens the picker (shown as `[D]Catalog` in the status bar / help).
- **fstab mount discovery** (`MasalaCatalog::discoverWeatherRoots`): pressing
  **`[D]` with no browser mode active** (a plain `qdless <file>` launch), or a
  **bare `--catalog`** (no path), opens a top-level picker of the weather-data
  mounts found in fstab (`$QDLESS_FSTAB` overrides the path for tests), each
  annotated with its model name. Classification is cheap-first: abort
  local/pseudo filesystems and system mountpoints (`/`, `/home`, `/boot`,
  `/var`, …) with no I/O; accept `s3fs#…` devices, anything under `/masala`, and
  paths matching a known model; then a single shallow `readdir` ("content
  probe") accepts remaining NFS mounts only if they show weather structure
  (producer-id / reftime / known-model / `datasets` child dirs, or cube/raster
  files). Well-known local GRIB directories that aren't separate fstab mounts
  (currently `/srv/data/grib`) are also included automatically when they exist.
  Picking a mount drops into the column picker rooted there; Esc returns
  to the mount list. Bare `--catalog` with no discoverable mounts exits with a
  stderr message (before ncurses).
- **s3fs-backed paths** are transparently redirected to their local on-disk
  cache copy: `DataSource::open` runs every path through
  `DataSource::localCachePath`, which parses fstab for `s3fs#…` mounts + their
  `use_cache=` dir and, when the requested file lives under such a mount and a
  cached copy exists, opens `<use_cache>[/<bucket>]/<rel>` instead so the file
  is mmap'd from local disk rather than round-tripped through the fuse layer.
  No-op off s3fs or for a not-yet-cached object; directory *listing* still goes
  through the mount.
- A cube becomes a `(parameter × level × leadtime)` source: lead times drive the
  time animation, level types/values drive `L`/cross-section, valid time =
  reference time + lead. Slices are read on demand (one file per slice,
  LRU-cached) — navigation never walks or `stat`s the tree, only one `readdir`
  per node expanded.
- **3D views** (`[3]` point cloud, `[v]` curtain, height-mode 2D cross-section)
  work when the active level group is a real vertical axis — `pressure` or
  `height`/`altitude` levels. Heights come from the level *type* (ISA
  hypsometric formula for pressure, identity for height/altitude) since the
  per-slice files carry no height field; `hybrid`/`depth`/`ground` groups have
  no derivable height and so offer no 3D. The point cloud samples each level
  on a coarse lat/lon lattice via `DataSource::sampleVolume` →
  `MasalaSource::sampleColumnProfile`. Headless check: add `--3d` to a `--dump`.
- Implementation: `QdlessCatalog.{h,cpp}` (filename parser + `MasalaCube` index +
  nav helpers) and `QdlessMasalaSource.{h,cpp}` (a `DataSource` over one cube that
  delegates rendering to a per-file `GridFilesSource`). Full design and the
  rotated-ll/Lambert rendering fix it required are in
  `docs/masala-catalog-plan.md` (§7–8).
- **GRIB** renders best on `rll`/`regular_ll` (MEPS, ECMWF, GFS); `lcc` works but
  is slow. **NetCDF** (`.nc` wave/ocean — WAM, NEMO) and **GRIB** on grids
  grid-files can't georeference render via a GDAL fallback: grid-files is tried
  first (stdout silenced — its geometry banners would corrupt the ncurses
  screen), and when `geometryResolvable()` is false ("Geometry not found")
  `DataSource::open` hands the file to `GdalRasterSource` (which assumes WGS84
  for a bare lon/lat geotransform). Grids that grid-files *can* read but not
  cache (geometry id 0, e.g. transverse Mercator GRIB2 "Geometry not
  configured") get their full lat/lon array cached in
  `GridFilesSource::cacheUnregisteredCoordinates`; without it every
  single-point lookup recomputes the whole grid.
  **Radar GeoTIFF nowcasts** (`.tif`, e.g. producer 110 `PPNFIN3`,
  laid out `<geometry>/<YYYYMMDD>/*.tif`) are recognised as a *raster cube*
  (`MasalaCatalog::isRasterCubeDir`) and opened as a time-animated
  `MultiFileSource` by `App::openCatalogRasterCube` — files are grouped by product
  (name after the leading timestamps), only the latest origin run is kept, and a
  multi-product dir prompts which product to open. `GdalRasterSource` reads the
  ODIM-style metadata these carry (`dataset1_data1_what_gain/offset/nodata`,
  `ForecastTimestamp`/`Timestamp`) so values come out scaled and times are correct.

## Sunlight / twilight shadow (`[u]`, `--sun`)

`[u]` toggles a day-night shadow over any geographic view, and all four zones
are drawn: civil (0°..−6°), nautical (−6°..−12°), astronomical (−12°..−18°)
twilight and night (< −18°). The sunlit side is left completely untouched so
the data keeps reading normally.

- **Astronomy comes from macgyver only** (`Fmi::Astronomy::solar_position` in
  `macgyver/Astronomy.h`), wrapped by `Solar::Sky` in
  `Qdless{Solar.h,Solar.cpp}`: one `Sky` per valid time (cached in `App::itsSky`,
  keyed by the timestamp), `Sky::elevationDeg(lat, lon)` per sample,
  `Sky::subsolar()` for the status message (solved as the longitude that
  maximises macgyver's own elevation — refraction is monotone in the geometric
  angle, so it cannot move the maximum). Do not hand-roll solar geometry here.
- **Shadowing is a per-sub-pixel blend toward neutral dark grey** (weights
  0.25 / 0.42 / 0.56 / 0.68 by zone). Grey, never blue: measured hue drift is
  < 1°, so a shaded cell still matches the palette legend — a colour cast would
  break that. Glyph-texture alternatives (shade blocks, braille stipple) were
  built and tried on real fields and read worse than the blend, so they were
  dropped; the blend also needs no glyph layer, which is what makes it work
  unchanged in Kitty/Sixel graphics modes and in PNG export.
- Every visual constant lives in one table (`styleFor` in `QdlessSolar.cpp`):
  blend weight, grey, and the no-data fill. Where the field has no value the
  zone paints an opaque grey (58→22) so the bands read as *areas*, not just as
  a wash over the data.
- Views are fed by one `App::SunPosition` callback (sub-pixel → lat/lon, false
  where the pixel must be left alone), so `applySunlight` is projection-blind.
  2D map: `viewportSunPosition` (through `uvToLatLon`). Globe: the
  inverse-orthographic ray-cast, so the terminator lands on the sphere. The
  four 3D renderers: `groundSunPosition` + `GroundFrame`, which
  inverse-projects onto the ground plane, rejects anything outside the data
  frame and **z-tests against the view's own z-buffer** so the point cloud /
  curtain / coastlines stay in front of the shadow (with a dense cloud the
  ground is legitimately invisible — that is not a bug; raise the threshold
  with `.`).
- Elevation is evaluated on a ≤128×128 screen lattice and bilinearly
  interpolated (`SunLattice`). The *angle* is interpolated, not lat/lon, so it
  stays correct across a projection seam; a NaN corner (off-grid / off-disc)
  falls back to an exact per-pixel solve.
- Headless check: `--sun` works with `--dump`, `--dump --globe` and
  `--dump --3d`; the 2D dump header gains
  `| sun: twilight shadow, subsolar 23.2°N 180.0°E`.

## Exit effects

- The roster lives in three index-aligned tables: `kNames` + the dispatch
  `switch` in `QdlessExitEffect.cpp`, and `kThemes` in
  `QdlessExitEffectCommon.h`. New effects are **appended** (index 330+), never
  inserted, so existing indices (and stored `{index, seed}` replays) stay
  valid. Listings (`--list-exit-effects`, the F8 picker) go through
  `exitEffectsInTheme`, which sorts by name, so the append order is invisible.
  Code that must single out effects looks them up by name, not index.
- The strongest effects use the view itself as the medium rather than drawing
  a diagram over a tinted background. `QdlessExitEffectEarth.cpp` has the
  toolkit for that: `FlowMap` (semi-Lagrangian advection of source coordinates
  through an analytic velocity field, with Clamp/Wrap/Open boundaries; pair
  Open with `bilinearMirrored`), `bilinear`, `fbm`/`vnoise`, `blurred`, and
  `dbzColour`; it lives in `QdlessExitEffectKit.h` so other effect files can
  share it.
- Globe effects (`QdlessExitEffectGlobe.cpp`) draw on a lit orthographic
  Earth with real coastlines: `earthMap()` rasterises the crude GSHHS file
  through `LandSea` on first use (0.5° grid, biome colours, plus three
  seamless 1° noise fields for clouds and plumes, built on a few threads:
  ~40 ms once per process), from the directory set by
  `setExitEffectCoastlineDir` (the App passes `--coastline-dir`). Without
  GSHHS the Earth renders as all ocean. Effects supply a `paint` callback
  (surface albedo/cloud per lat/lon) and a `glow` callback (emitted light),
  and `splat` tracers at an altitude above the surface.
- `ee_detail::g_frameSink` captures frames headlessly: when set, `present()`
  hands each frame to it and `runFrames()` neither sleeps nor polls stdin
  (and the random foot stomp is disabled). Use it to look at an effect frame
  by frame and to check its per-frame cost, which must stay well under the
  33 ms frame budget at full-terminal sizes.

## Documentation

- `README.md` is the overview; `docs/user-guide.md` documents every feature,
  view and key. Keep both in sync with the `?` help screens
  (`UI::popupHelp`) when adding or changing keys.
- The screenshots and animations in `docs/images/` are captured from live
  sessions by `scripts/doc-capture/` (pty + pyte emulator + rasteriser; see
  its README). Re-run the affected scene after changing what a view looks
  like. Animations are WebP (about half the size of GIF for this content).
- GDAL/PROJ errors are silenced for the whole interactive session
  (`runInteractive` installs `CPLQuietErrorHandler` globally) because
  anything on stderr lands on top of the ncurses screen; `--dump` keeps them.

## Key dependencies

- SmartMet libraries: `newbase` (querydata), `macgyver`, `smarttools`,
  `gis`, `calculator`, `imagine` (PNG export only)
- ncurses (`ncursesw`) — keyboard / mouse input only; map and popups are
  rendered via raw ANSI escape sequences for full opacity control
- jsoncpp — palette and config file parsing
- netcdf-cxx4 — gshhg-gmt-nc4 binned-NetCDF coastline reader
- gshhg-gmt-nc4 (runtime) — coastline / border / river data
- Boost (program_options, regex, iostreams, thread)

## Code conventions

- `kFloatMissing` (newbase) marks missing values in querydata
- Sentinel detection: `Palette::lookup` treats `|value| > 1e10` as missing
- Out-of-palette-range values render as `transparent` Rgb (terminal default
  bg), not clamped to the nearest band — e.g. precipitation < 0.1 mm shows
  no colour. Exception: the fallback `Palette::builtinRamp` (no named
  palette) interpolates continuously and clamps to its end colours; its range
  is the current time step over the viewport (`App::sampleViewportStats`)
- Popups bypass ncurses for the body (raw ANSI), use ncurses only for the
  status / timeline windows and `wgetch` for input
- Coordinate convention: `NFmiArea` uses image-coords (Y=0 at top = north,
  Y=Height = south)
- Viewport (`uMin..uMax, vMin..vMax`) is a sub-rectangle of `NFmiArea` in
  `[0..1]` so it works for any SmartMet projection

## Testing notes

Most features are interactive (ncurses event loop). For non-tty contexts
use `qdless --dump <file>` which renders one frame to stdout and exits.
The header line shows the resolved palette, coast polyline counts, data
range and time, useful for sanity-checking from scripts / CI.
