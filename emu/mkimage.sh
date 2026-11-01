#!/bin/bash
# Build a raw FAT32 SD-card image (MBR + one partition) for the emulator.
# Usage: mkimage.sh OUT.img SRC_DIR   (SRC_DIR's contents become the card root)
set -euo pipefail

out=$1
src=$2
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

hdiutil create -quiet -size 96m -fs "MS-DOS FAT32" -volname EMUSD \
	-layout MBRSPUD "$tmp/card.dmg"
dev=$(hdiutil attach -nobrowse "$tmp/card.dmg" | awk '/EMUSD/ {print $1}')
mnt=$(mount | awk -v d="$dev" '$1 == d {print $3}')
cp -RX "$src"/. "$mnt"/
dot_clean -m "$mnt"
rm -rf "$mnt"/.fseventsd "$mnt"/.Spotlight-V100 "$mnt"/.Trashes 2>/dev/null || true
hdiutil detach -quiet "$dev"
hdiutil convert -quiet -format UDTO -o "$tmp/card" "$tmp/card.dmg"
mv "$tmp/card.cdr" "$out"
ls -l "$out"
