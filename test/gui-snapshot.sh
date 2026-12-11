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

# 2. Window size and full-resolution map in Kitty mode (S toggles graphics)
report=$("$GUI" --snapshot "$OUT/kitty.png" --size 1600x900 --keys S --report-images \
  -- "$QDLESS" "$DATA" 2>&1 >/dev/null)
size=$(png_size "$OUT/kitty.png" 2>/dev/null)
[ "$size" = "1600x900" ] && pass "png-size" || fail "png-size" "got '$size'"
if why=$(full_res_map <<<"$report" 2>&1); then
  pass "kitty-full-res ($why)"
else
  fail "kitty-full-res" "$why"
fi

echo "$failures failure(s)"
[ "$failures" -eq 0 ]
