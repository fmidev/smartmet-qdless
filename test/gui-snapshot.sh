#!/bin/bash
# Headless end-to-end checks of qdless-gui: run the real qdless inside the
# built-in terminal emulator, render the window to PNG and inspect it.
# Needs no display. Run from the test directory (make test does).

set -u
cd "$(dirname "$0")"

GUI=../qdless-gui
QDLESS=$(realpath ../qdless)
DATA=/usr/share/smartmet/test/data/metcoop/metcoop.sqd
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT

failures=0
pass() { echo "ok   $1"; }
fail() { echo "FAIL $1: $2"; failures=$((failures + 1)); }

# Distinct colours inside the map area (everything above the bottom 3 text
# rows; the status / timeline rows are text and would only add a few).
map_colours() {
  magick "$1" -crop 100%x85%+0+0 +repage -format %k info:
}

png_size() {
  magick identify -format %wx%h "$1"
}

if [ ! -f "$DATA" ]; then
  echo "skip: $DATA missing (install smartmet-test-data)"
  exit 0
fi

# 1. Sequence inventory: qdless start-up plus the main popups must use only
#    sequences the emulator implements.
for keys in "" "?" "p" "L" "S"; do
  name="inventory${keys:+-$keys}"
  args=(--snapshot "$OUT/$name.png" --size 1600x900 --report-unknown)
  [ -n "$keys" ] && args+=(--keys "$keys")
  err=$("$GUI" "${args[@]}" -- "$QDLESS" "$DATA" 2>&1 >/dev/null)
  if grep -q '^unknown=0$' <<<"$err"; then
    pass "$name"
  else
    fail "$name" "$(tr '\n' ' ' <<<"$err")"
  fi
done

# Exit status 0 when the report on stdin shows an image covering the whole
# map area (every cell column, all rows but the 3 text rows) at one image
# pixel per screen pixel.
full_res_map() {
  python3 -I -c '
import re, sys
r = sys.stdin.read()
cw, ch, cols, rows = map(int, re.search(r"cell=(\d+)x(\d+) grid=(\d+)x(\d+)", r).groups())
want = (cols * cw, (rows - 3) * ch)
sizes = [tuple(map(int, m)) for m in re.findall(r"image=(\d+)x(\d+)", r)]
print("want %dx%d, have %s" % (want + (sizes,)), file=sys.stderr)
sys.exit(0 if want in sizes else 1)'
}

# 2. Window size, and S still toggles the map back to block glyphs
report=$("$GUI" --snapshot "$OUT/block.png" --size 1600x900 --keys S --report-images \
  -- "$QDLESS" "$DATA" 2>&1 >/dev/null)
size=$(png_size "$OUT/block.png" 2>/dev/null)
[ "$size" = "1600x900" ] && pass "png-size" || fail "png-size" "got '$size'"
if full_res_map <<<"$report" >/dev/null 2>&1; then
  fail "s-toggles-block" "still a full-resolution image after S"
else
  pass "s-toggles-block"
fi

# 3. Under qdless-gui, qdless starts in Kitty mode (no S needed) and moves
#    frames through shared memory, never base64
report=$("$GUI" --snapshot "$OUT/default.png" --size 1600x900 --report-images \
  -- "$QDLESS" "$DATA" 2>&1 >/dev/null)
if why=$(full_res_map <<<"$report" 2>&1); then
  pass "gui-defaults-to-kitty"
else
  fail "gui-defaults-to-kitty" "$why"
fi
shm=$(sed -n 's/^shm-frames=//p' <<<"$report")
[ "${shm:-0}" -gt 0 ] && pass "frames-via-shm ($shm)" || fail "frames-via-shm" "shm-frames=${shm:-none}"

# 4. Resizing mid-run re-lays out the screen and the map fills the new size
report=$("$GUI" --snapshot "$OUT/resized.png" --size 1600x900 --keys resize:1200x700 \
  --report-images -- "$QDLESS" "$DATA" 2>&1 >/dev/null)
size=$(png_size "$OUT/resized.png" 2>/dev/null)
[ "$size" = "1200x700" ] && pass "resize-png-size" || fail "resize-png-size" "got '$size'"
if why=$(full_res_map <<<"$report" 2>&1); then
  pass "snapshot-resize-mid-run"
else
  fail "snapshot-resize-mid-run" "$why"
fi

# 5. No shared-memory frames left behind
leftover=$(ls /dev/shm 2>/dev/null | grep -c '^qdless-')
[ "$leftover" -eq 0 ] && pass "shm-no-leak" || fail "shm-no-leak" "$leftover /dev/shm/qdless-* left"

# 6. qdless -X: argument checks and the re-exec of qdless-gui
msg=$("$QDLESS" -X --dump "$DATA" 2>&1)
rc=$?
[ $rc -eq 1 ] && [ "$msg" = "qdless: -X cannot be combined with --dump" ] && pass "x-rejects-dump" ||
  fail "x-rejects-dump" "rc=$rc '$msg'"
msg=$(env -u DISPLAY -u WAYLAND_DISPLAY "$QDLESS" -X "$DATA" 2>&1)
rc=$?
[ $rc -eq 1 ] && [ "$msg" = "qdless: -X needs a graphical display" ] && pass "x-needs-display" ||
  fail "x-needs-display" "rc=$rc '$msg'"
mkdir -p "$OUT/bin"
cat >"$OUT/bin/qdless-gui" <<EOF2
#!/bin/sh
printf '%s\n' "\$@" > "$OUT/gui-args"
EOF2
chmod +x "$OUT/bin/qdless-gui"
PATH="$OUT/bin:$PATH" DISPLAY=:99 "$QDLESS" -X -p Temperature "$DATA" >/dev/null 2>&1
expected=$(printf '%s\n' -- "$QDLESS" -p Temperature "$DATA")
[ "$(cat "$OUT/gui-args" 2>/dev/null)" = "$expected" ] && pass "x-execs-qdless-gui" ||
  fail "x-execs-qdless-gui" "args: $(tr '\n' ' ' <"$OUT/gui-args" 2>/dev/null)"
msg=$(PATH="$OUT/nonexistent" DISPLAY=:99 "$QDLESS" -X "$DATA" 2>&1)
rc=$?
[ $rc -eq 1 ] && [ "$msg" = "qdless: -X needs the smartmet-qdless-gui package" ] &&
  pass "x-missing-gui" || fail "x-missing-gui" "rc=$rc '$msg'"

# 8. 3D, curtain and globe views draw native-resolution rasters too
DATA3D=/usr/share/smartmet/test/data/ecpainepinta/200809090714_ecmwf_skandinavia_painepinta240h.sqd
view_full_res() {  # name, extra snapshot args...
  local name=$1
  shift
  local report why
  report=$("$GUI" --snapshot "$OUT/$name.png" --size 1600x900 --report-images "$@" 2>&1 >/dev/null)
  echo "$report" >"$OUT/$name.report"
  if why=$(full_res_map <<<"$report" 2>&1); then pass "$name"; else fail "$name" "$why"; fi
}
if [ -f "$DATA3D" ]; then
  view_full_res 3d-full-res -- "$QDLESS" --3d "$DATA3D"
  view_full_res curtain-full-res --keys v -- "$QDLESS" "$DATA3D"
else
  echo "skip: $DATA3D missing"
fi
view_full_res globe-full-res -- "$QDLESS" --globe --globe-surface both "$DATA"

# Zoomed in, the globe's limb / outline overlays must be drawn into the image,
# not as braille glyphs punching holes in it.
view_full_res globe-zoomed --keys plus,plus,plus,plus -- "$QDLESS" --globe --globe-surface both "$DATA"
braille=$(sed -n 's/^braille-cells=//p' "$OUT/globe-zoomed.report")
if [ "${braille:-x}" = 0 ]; then pass "globe-no-braille"; else fail "globe-no-braille" "braille-cells=${braille:-?}"; fi

# The globe disc must be round. It is fitted to the map height, so its
# width along the centre row (a thin band; text rows are far away) must
# match the map height.
map_h=$(sed -n 's/^image=[0-9]*x//p' "$OUT/globe-full-res.report" | head -1)
band_w=$(magick "$OUT/globe-full-res.png" -crop "1600x6+0+$((map_h / 2 - 3))" +repage \
  -fuzz 3% -trim -format %w info: 2>/dev/null)
if python3 -I -c 'import sys; w, h = map(int, sys.argv[1:3]); sys.exit(0 if abs(w / h - 1) < 0.02 else 1)' \
  "${band_w:-0}" "$map_h" 2>/dev/null; then
  pass "globe-is-round (width $band_w vs height $map_h)"
else
  fail "globe-is-round" "disc width ${band_w:-?} vs map height $map_h"
fi

# 7. Window mode under a headless Wayland compositor (skipped without weston)
if command -v weston >/dev/null; then
  export XDG_RUNTIME_DIR="$OUT/xdg"
  mkdir -m 700 "$XDG_RUNTIME_DIR"
  weston --backend=headless --socket=qdless-test --width=1920 --height=1200 \
    >"$OUT/weston.log" 2>&1 &
  weston_pid=$!
  for _ in $(seq 50); do [ -S "$XDG_RUNTIME_DIR/qdless-test" ] && break; sleep 0.1; done
  win() { env -u DISPLAY WAYLAND_DISPLAY=qdless-test GDK_BACKEND=wayland "$GUI" "$@"; }

  report=$(win --size 1200x700 --selftest "$OUT/win.png" --keys "?,Esc" --report-images \
    -- "$QDLESS" "$DATA" 2>&1 >/dev/null)
  rc=$?
  size=$(png_size "$OUT/win.png" 2>/dev/null)
  [ $rc -eq 0 ] && [ "$size" = "1200x700" ] && pass "window-selftest" ||
    fail "window-selftest" "rc=$rc size='$size' $(tr '\n' ' ' <<<"$report")"
  if why=$(full_res_map <<<"$report" 2>&1); then
    pass "window-full-res"
  else
    fail "window-full-res" "$why"
  fi

  win --size 1200x700 --selftest "$OUT/winr.png" --keys "resize:1000x600" \
    -- "$QDLESS" "$DATA" >/dev/null 2>&1
  size=$(png_size "$OUT/winr.png" 2>/dev/null)
  [ "$size" = "1000x600" ] && pass "window-resize" || fail "window-resize" "got '$size'"

  msg=$(win --selftest "$OUT/winx.png" -- /bin/sh -c 'exit 3' 2>&1)
  rc=$?
  [ $rc -eq 3 ] && grep -q "qdless exited with status 3" <<<"$msg" && pass "window-child-exit" ||
    fail "window-child-exit" "rc=$rc '$msg'"

  left=$(pgrep -f "^$QDLESS $DATA" | wc -l)
  [ "$left" -eq 0 ] && pass "window-close-kills-child" ||
    fail "window-close-kills-child" "$left qdless processes left"
  # SIGTERM / SIGINT (Ctrl-C in the launching terminal) must clean up too
  for sig in TERM INT; do
    # exec, so that $! is qdless-gui itself and not a subshell
    (exec env -u DISPLAY WAYLAND_DISPLAY=qdless-test GDK_BACKEND=wayland \
      "$GUI" --size 800x500 -- "$QDLESS" "$DATA" >/dev/null 2>&1) &
    gui_pid=$!
    for _ in $(seq 50); do
      ls /dev/shm 2>/dev/null | grep -q "^qdless-ptr-$gui_pid" && pgrep -P "$gui_pid" >/dev/null && break
      sleep 0.1
    done
    sleep 1
    kill -"$sig" "$gui_pid"
    for _ in $(seq 50); do kill -0 "$gui_pid" 2>/dev/null || break; sleep 0.1; done
    if kill -0 "$gui_pid" 2>/dev/null; then  # ignored the signal: fail, don't hang
      kill -9 "$gui_pid"
      sleep 0.5
      pkill -9 -f "^$QDLESS $DATA"
    fi
    wait "$gui_pid" 2>/dev/null
    left=$(pgrep -f "^$QDLESS $DATA" | wc -l)
    ptr=$(ls /dev/shm 2>/dev/null | grep -c "^qdless-ptr-$gui_pid")
    [ "$left" -eq 0 ] && [ "$ptr" -eq 0 ] && pass "window-sig$sig-cleans-up" ||
      fail "window-sig$sig-cleans-up" "$left qdless left, $ptr pointer objects left"
  done

  leftover=$(ls /dev/shm 2>/dev/null | grep -c '^qdless-')
  [ "$leftover" -eq 0 ] && pass "window-shm-no-leak" || fail "window-shm-no-leak" "$leftover left"

  kill "$weston_pid" 2>/dev/null
  wait "$weston_pid" 2>/dev/null
else
  echo "skip: weston not installed, window-mode checks not run"
fi

echo "$failures failure(s)"
[ "$failures" -eq 0 ]
