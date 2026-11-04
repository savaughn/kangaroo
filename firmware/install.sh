#!/bin/bash
# Copy the custom firmware to a SAROO SD card, keeping SAROO's files, stage
# the FPGA update, and eject the card.
#   install.sh [/Volumes/CARD]          install (default /Volumes/saturnsd)
#   install.sh --restore [/Volumes/CARD] put SAROO's files back
# FPGA_RBF=/path/to/SSMaster.rbf also stages that FPGA file. Nothing is staged
# without it: test a bitstream with the SDRAM check first (fpga/TESTPLAN.md).
# Once this firmware runs, mcuapp.bin and ssfirm.bin can also be staged in
# SAROO/update and installed from the Start page (FIRMWARE_UPDATE.md).
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
restore=0
if [ "${1:-}" = "--restore" ]; then restore=1; shift; fi
card=${1:-/Volumes/saturnsd}
dir="$card/SAROO"
[ -d "$dir" ] || { echo "no $dir"; exit 1; }
new_rbf=${FPGA_RBF:-}

if [ $restore = 1 ]; then
	for f in mcuapp ssfirm; do
		[ -f "$dir/${f}_saroo.bin" ] && cp "$dir/${f}_saroo.bin" "$dir/$f.bin"
	done
	echo "SAROO firmware restored in $dir"
else
	new_mcuapp="$here/mcu/build/mcuapp.bin"
	new_ssfirm="$here/saturn/ssfirm.bin"
	for f in mcuapp ssfirm; do
		eval new=\$new_$f
		# Keep the first SAROO copy we see; never replace it with ours.
		if [ ! -f "$dir/${f}_saroo.bin" ] && ! cmp -s "$dir/$f.bin" "$new"; then
			cp "$dir/$f.bin" "$dir/${f}_saroo.bin"
		fi
		cp "$new" "$dir/$f.bin"
	done
	echo "custom firmware installed in $dir"

	# The MCU flashes this file from the Start menu (Start > Update FPGA).
	if [ -n "$new_rbf" ]; then
		[ -f "$new_rbf" ] || { echo "no FPGA file at $new_rbf"; exit 1; }
		mkdir -p "$dir/update"
		cp "$new_rbf" "$dir/update/SSMaster.rbf"
		echo "FPGA update staged: $dir/update/SSMaster.rbf"
	fi
fi
dot_clean -m "$card" 2>/dev/null || true
ls -l "$dir"/mcuapp*.bin "$dir"/ssfirm*.bin
[ -z "$new_rbf" ] || [ $restore = 1 ] || ls -l "$dir/update/SSMaster.rbf"

sync
diskutil eject "$card"
echo "ejected $card"
