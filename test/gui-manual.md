# qdless -X manual checks

`test/gui-snapshot.sh` covers the emulator, snapshot mode and the window under
headless weston (key handling, resize, child exit, shutdown, shm cleanup).
These need a real desktop session and a person:

- [ ] `qdless -X <file>` opens a window titled `qdless — <file>`; the map is
      pixel-sharp (no block glyphs) and fills the window.
- [ ] Mouse: drag pans, wheel zooms at the cursor, click opens the time-series
      probe, double-click zooms; the probe popup follows the click.
- [ ] Popups (`?`, `p`, `l`, `g`, `/`, `M`) open over the map and close with
      Esc without delay.
- [ ] Space animates; resizing the window while animating keeps it running and
      the map refills the new size.
- [ ] HiDPI (scale 2): text is sharp, the map uses device pixels.
- [ ] Both Wayland and X11 (`GDK_BACKEND=x11 qdless -X <file>`).
- [ ] Closing the window: `pgrep qdless` is empty, no `/dev/shm/qdless-*`.
- [ ] `kill -9` the qdless child: the window closes and the status is printed.
