#!/bin/sh
# Usage: sim/run_bk.sh [seed] [nrand] [extra iverilog flags]
# Builds the whole SSMaster top (hoisted for Icarus; stubs.v stands in for the
# PLL and the FIFO) and runs the backup-cart testbench against the SDRAM model.
cd "$(dirname "$0")"
seed=${1:-1}; nrand=${2:-3000}; shift 2 2>/dev/null
mkdir -p out
python3 hoist.py --wires ../rtl/SSMaster.v out/SSMaster_sim.v || exit 1
iverilog -g2005 -Wall -Wno-timescale -o out/tb_bk.vvp -DSEED=$seed -DNRAND=$nrand "$@" \
	tb_bk.v sdram_model.v stubs.v out/SSMaster_sim.v ../rtl/memhub.v ../rtl/tsdram.v \
	../rtl/cacheblk.v ../rtl/cachebus.v || exit 1
vvp -n out/tb_bk.vvp
