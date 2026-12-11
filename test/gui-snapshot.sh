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

echo "$failures failure(s)"
[ "$failures" -eq 0 ]
