#!/bin/sh
# Boot one image with both CD backends, then diff the command logs and tile
# the screenshots.
#
#   ./compare.sh game.cue [seconds] [outdir] [extra ssrun args...]
#
# Writes OUT/stock, OUT/saroo (screenshots, frames.txt, cdb.log), OUT/shots.png
# and OUT/diff.txt.
set -e
cd "$(dirname "$0")"
CUE=$1
SECS=${2:-30}
NAME=$(basename "$CUE" .cue | tr -c 'A-Za-z0-9\n' '_')
OUT=${3:-runs/$NAME}
[ $# -ge 3 ] && shift 3 || shift $#
mkdir -p "$OUT"

./ssrun --backend stock --cue "$CUE" --out "$OUT/stock" --seconds "$SECS" --shot-every 5 "$@" 2>"$OUT.stock.err" &
./ssrun --backend saroo --cue "$CUE" --out "$OUT/saroo" --seconds "$SECS" --shot-every 5 "$@" 2>"$OUT.saroo.err" &
wait
mv "$OUT.stock.err" "$OUT/stock/stderr.txt"
mv "$OUT.saroo.err" "$OUT/saroo/stderr.txt"
python3 contact.py "$OUT/shots.png" "$OUT/stock" "$OUT/saroo"
python3 cdbdiff.py "$OUT/stock/cdb.log" "$OUT/saroo/cdb.log" > "$OUT/diff.txt" || true
tail -1 "$OUT/diff.txt"
echo "$OUT/shots.png  $OUT/diff.txt"
